#include "native/dwarf.h"

#include <format>
#include <utility>

#include "native/emit.h"

namespace loonie::native::dwarf {
namespace {

// Numbers from the standard. A kind of entry is a tag and a list of attributes, each with the
// form that its value is written in.
enum Tag {
  EnumTag = 0x04, ParameterTag = 0x05, BlockTag = 0x0b, MemberTag = 0x0d, PointerTag = 0x0f,
  ProgramTag = 0x11, StructTag = 0x13, InlinedCallTag = 0x1d, NumberTag = 0x24,
  EnumeratorTag = 0x28, FunctionTag = 0x2e, VariableTag = 0x34
};
enum Attribute {
  Location = 0x02, Name = 0x03, ByteSize = 0x0b, Lines = 0x10, Start = 0x11, Size = 0x12,
  Language = 0x13, Directory = 0x1b, ConstantValue = 0x1c, IsInlined = 0x20, Producer = 0x25,
  WhichFunction = 0x31, MemberOffset = 0x38, File = 0x3a, Line = 0x3b, Meaning = 0x3e,
  FrameBase = 0x40, WhichType = 0x49, Ranges = 0x55, CallColumn = 0x57, CallFile = 0x58,
  CallLine = 0x59
};
enum Form {
  Address = 0x01, TwoBytes = 0x05, EightBytes = 0x07, Text = 0x08, OneByte = 0x0b,
  Number = 0x0f, Entry = 0x13, Offset = 0x17, Steps = 0x18
};
enum Step { AddressOf = 0x03, Follow = 0x06, Plus = 0x23, Register0 = 0x50, FromFrame = 0x91 };

struct KindInfo {
  Tag tag;
  bool canContainOthers;
  std::vector<std::pair<Attribute, Form>> attributes;
};

// In the order of the enum.
const KindInfo kKinds[] = {
    {ProgramTag, true,
     {{Producer, Text}, {Language, TwoBytes}, {Name, Text}, {Directory, Text}, {Lines, Offset},
      {Start, Address}, {Size, EightBytes}}},
    {FunctionTag, true,
     {{Name, Text}, {File, Number}, {Line, Number}, {Start, Address}, {Size, EightBytes},
      {FrameBase, Steps}}},
    // Without code: the calls that have been replaced by its body point here.
    {FunctionTag, false, {{Name, Text}, {File, Number}, {Line, Number}, {IsInlined, OneByte}}},
    {InlinedCallTag, true,
     {{WhichFunction, Entry}, {Ranges, Offset}, {CallFile, Number}, {CallLine, Number},
      {CallColumn, Number}}},
    {BlockTag, true, {{Ranges, Offset}}},
    {ParameterTag, false, {{Name, Text}, {WhichType, Entry}, {Location, Steps}}},
    {VariableTag, false, {{Name, Text}, {WhichType, Entry}, {Location, Steps}}},
    {NumberTag, false, {{Name, Text}, {Meaning, OneByte}, {ByteSize, Number}}},
    {PointerTag, false, {{ByteSize, Number}, {WhichType, Entry}}},
    {PointerTag, false, {{ByteSize, Number}}},
    {StructTag, true, {{Name, Text}, {ByteSize, Number}}},
    {MemberTag, false, {{Name, Text}, {WhichType, Entry}, {MemberOffset, Number}}},
    {EnumTag, true, {{Name, Text}, {ByteSize, Number}}},
    {EnumeratorTag, false, {{Name, Text}, {ConstantValue, Number}}},
};

// Seven bits in every byte, the lowest first. The highest bit says that more follow.
void append(Expression& steps, int64_t value) {
  while (true) {
    auto bits = static_cast<uint8_t>(value & 0x7f);
    value >>= 7;
    bool isLast = value == ((bits & 0x40) ? -1 : 0);
    steps.push_back(isLast ? bits : bits | 0x80);
    if (isLast) return;
  }
}

}  // namespace

Expression inFrame(int64_t offset) {
  Expression steps = {FromFrame};
  append(steps, offset);
  return steps;
}

void follow(Expression& steps, int64_t offset) {
  steps.insert(steps.end(), {Follow, Plus});
  append(steps, offset);
}

Expression framePointer(const Target& target) {
  return {static_cast<uint8_t>(Register0 + (target.arch == Target::Arch::Arm64 ? 29 : 6))};
}

void Writer::entry(Kind kind) { number(static_cast<int>(kind) + 1); }
void Writer::text(std::string_view value) { line(".asciz " + quoted(value)); }
void Writer::number(uint64_t value) { line(std::format(".uleb128 {}", value)); }
void Writer::byte(int value) { line(std::format(".byte {}", value)); }

void Writer::expression(const Expression& steps) {
  number(steps.size());
  for (uint8_t step : steps) byte(step);
}

void Writer::address(const std::string& symbol, int64_t offset) {
  number(9);
  byte(AddressOf);
  line(std::format(".quad {} + {}", symbol, offset));
}

void Writer::reference(const std::string& label) {
  line(std::format(".long {} - {}", label, local("info", 0)));
}

// On macOS every section of one assembly file starts at 0, and a tool that knows about files
// joins them later.
void Writer::offset(const std::string& label, const std::string& section) {
  line(isMacOS() ? std::format(".long {} - {}", label, section) : ".long " + label);
}

std::string Writer::distance(const std::string& from, const std::string& to) {
  std::string bytes = std::format("{} - {}", to, from);
  if (!isMacOS()) return bytes;
  // With aligned code in between, the assembler there leaves the subtraction to others, and
  // dsymutil does not know how to do it. If the result has a name, the assembler does it.
  std::string name = local("distance", distances_++);
  line(std::format(".set {}, {}", name, bytes));
  return name;
}

std::string Writer::local(std::string_view name, int number) const {
  return std::format("{}debug_{}_{}", isMacOS() ? "L" : ".L", name, number);
}

std::string Writer::startOf(std::string_view section) const {
  return isMacOS() ? std::format(".section __DWARF,__debug_{},regular,debug", section)
                   : std::format(".section .debug_{},\"\",%progbits", section);
}

// The numbers of the kinds count from 1, because 0 means that there are no more.
std::string kindTable() {
  std::string out;
  int number = 0;
  for (const KindInfo& kind : kKinds) {
    out += std::format("  .uleb128 {}, {}\n  .byte {}\n", ++number, static_cast<int>(kind.tag),
                       kind.canContainOthers ? 1 : 0);
    for (auto [attribute, form] : kind.attributes) {
      out += std::format("  .uleb128 {}, {}\n", static_cast<int>(attribute),
                         static_cast<int>(form));
    }
    out += "  .uleb128 0, 0\n";
  }
  return out + "  .byte 0\n";
}

}  // namespace loonie::native::dwarf
