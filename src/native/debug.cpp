#include "native/debug.h"

#include <algorithm>
#include <format>
#include <set>
#include <utility>
#include <vector>

#include "native/select.h"

namespace loonie::native {
namespace {

// A part of a program without a gap, between two labels.
struct Range {
  std::string from, to;
};

// Numbers from the DWARF standard. A kind of entry is a tag and a list of attributes, each
// with the form that its value is written in.
enum Tag { ProgramTag = 0x11, InlinedCallTag = 0x1d, FunctionTag = 0x2e };
enum Attribute {
  Name = 0x03, Lines = 0x10, Start = 0x11, Size = 0x12, Language = 0x13, Directory = 0x1b,
  IsInlined = 0x20, Producer = 0x25, WhichFunction = 0x31, File = 0x3a, Line = 0x3b,
  Ranges = 0x55, CallColumn = 0x57, CallFile = 0x58, CallLine = 0x59
};
enum Form {
  Address = 0x01, TwoBytes = 0x05, EightBytes = 0x07, Text = 0x08, OneByte = 0x0b,
  Number = 0x0f, Entry = 0x13, Offset = 0x17
};

struct KindInfo {
  Tag tag;
  bool canContainOthers;
  std::vector<std::pair<Attribute, Form>> attributes;
};

// The entries of the tree in .debug_info.
enum Kind { Program, Function, InlinedFunction, InlinedCall };
const KindInfo kKinds[] = {
    {ProgramTag, true,
     {{Producer, Text}, {Language, TwoBytes}, {Name, Text}, {Directory, Text}, {Lines, Offset},
      {Start, Address}, {Size, EightBytes}}},
    {FunctionTag, true,
     {{Name, Text}, {File, Number}, {Line, Number}, {Start, Address}, {Size, EightBytes}}},
    // Without code: the calls that have been replaced by its body point here.
    {FunctionTag, false, {{Name, Text}, {File, Number}, {Line, Number}, {IsInlined, OneByte}}},
    {InlinedCallTag, true,
     {{WhichFunction, Entry}, {Ranges, Offset}, {CallFile, Number}, {CallLine, Number},
      {CallColumn, Number}}},
};

// Loonie has no number of its own there. With the one for C99, debuggers know what a line
// and a call are, and need no more.
constexpr int kLanguage = 0x0c;

class DebugWriter {
 public:
  DebugWriter(Listing& listing, const ir::Module& module, const Target& target)
      : listing_(listing), module_(module), target_(target) {}

  void run(const std::string& directory) {
    for (const auto& function : module_.functions) {
      bool isNew = std::ranges::find(files_, function->source->file) == files_.end();
      if (!isNew) continue;
      files_.push_back(function->source->file);
      names_ += std::format("  .file {} {}\n", files_.size(), quoted(function->source->name));
    }
    auto part = listing_.functions.begin();
    for (const auto& function : module_.functions) {
      if (function->isUsed) describe(*function, *part++);
    }
    // Only for debuggers: nothing else needs a way through the frames.
    if (!isMacOS()) names_ += "  .cfi_sections .debug_frame\n";
    listing_.functions.front().lines.insert(listing_.functions.front().lines.begin(),
                                            {names_.substr(0, names_.size() - 1)});
    write(directory);
  }

 private:
  // --- Lines ---

  // Counts from 1, in the order of the .file lines.
  size_t fileNumber(int file) const {
    return std::ranges::find(files_, file) - files_.begin() + 1;
  }

  // Where a debugger finds the caller of a function, if it stops at this point. It could guess
  // that if every function began with making its frame. The numbers are those of the DWARF
  // standard: the frame pointer is register 29 or 6, the stack pointer 31 or 7. The address
  // in question is that of the stack pointer in front of the call.
  std::string whereIsCaller(ir::Frame frame) const {
    bool isArm = target_.arch == Target::Arch::Arm64;
    if (frame == ir::Frame::None) {
      return isArm ? "  .cfi_def_cfa 31, 0\n  .cfi_restore 29\n  .cfi_restore 30"
                   : "  .cfi_def_cfa 7, 8\n  .cfi_restore 6";
    }
    bool isLinked = frame == ir::Frame::Linked;
    return isArm ? std::format("  .cfi_def_cfa {}, 16\n  .cfi_offset 29, -16\n  .cfi_offset 30, -8",
                               isLinked ? 29 : 31)
                 : std::format("  .cfi_def_cfa {}, 16\n  .cfi_offset 6, -16", isLinked ? 6 : 7);
  }

  void describe(const ir::Function& function, Listing::Part& part) {
    std::vector<std::vector<Range>> ranges(function.inlineSites.size());
    std::vector<int> open;  // the inlined calls around the current instruction, outermost first
    std::vector<ir::Line> lines;
    Loc last = kNoLoc;
    auto locate = [&](Loc loc, std::string_view more) {
      lines.push_back({std::format("  .loc {} {} {}{}", fileNumber(loc.file), loc.line,
                                   loc.column, more)});
      last = loc;
    };
    auto closeTo = [&](size_t depth) {
      if (open.size() == depth) return;
      std::string label = newLabel(lines);
      for (; open.size() > depth; open.pop_back()) ranges[open.back()].back().to = label;
    };
    std::string start;
    ir::Frame frame = ir::Frame::None;
    bool isBody = false;  // behind the part that makes the stack frame
    for (ir::Line& line : part.lines) {
      bool isLabel = !line.text.starts_with(' ');
      if (isLabel && start.empty() && line.text.ends_with(symbolOf(function) + ":")) {
        start = line.text.substr(0, line.text.size() - 1);
        lines.push_back(std::move(line));
        lines.push_back({"  .cfi_startproc"});
        if (function.loc.line > 0) locate(function.loc, "");
        continue;
      }
      if (!isLabel && line.frame != frame && !start.empty()) {
        frame = line.frame;
        lines.push_back({whereIsCaller(frame)});
      }
      if (line.loc.line > 0) {
        std::vector<int> around;
        for (int site = line.inlinedAt; site >= 0; site = function.inlineSites[site].parent) {
          around.push_back(site);
        }
        std::ranges::reverse(around);
        size_t same = std::ranges::mismatch(open, around).in1 - open.begin();
        closeTo(same);
        if (same < around.size()) {
          std::string label = newLabel(lines);
          for (size_t i = same; i < around.size(); ++i) {
            ranges[around[i]].push_back({label, ""});
          }
          open = std::move(around);
        }
        if (!isBody || line.loc != last) locate(line.loc, isBody ? "" : " prologue_end");
        isBody = true;
      }
      lines.push_back(std::move(line));
    }
    closeTo(0);
    std::string end = newLabel(lines);
    lines.push_back({"  .cfi_endproc"});
    part.lines = std::move(lines);

    entry(Function);
    text(function.name);
    place(function);
    out_ += std::format("  .quad {}, {} - {}\n", start, end, start);
    calls(function, ranges, -1);
    out_ += "  .byte 0\n";
  }

  std::string newLabel(std::vector<ir::Line>& lines) {
    std::string label = local("range", labels_++);
    lines.push_back({label + ":"});
    return label;
  }

  // --- The tree of functions ---

  // The calls that were inlined into `parent`, which is one itself or -1.
  void calls(const ir::Function& function, const std::vector<std::vector<Range>>& ranges,
             int parent) {
    for (size_t i = 0; i < ranges.size(); ++i) {
      const ir::InlineSite& site = function.inlineSites[i];
      if (site.parent != parent || ranges[i].empty()) continue;
      inlined_.insert(site.callee);
      entry(InlinedCall);
      out_ += std::format("  .long {} - {}\n", local("inlined", site.callee), local("info", 0));
      offsetOf(local("ranges", tables_));
      out_ += std::format("  .uleb128 {}, {}, {}\n", fileNumber(site.call.file), site.call.line,
                          site.call.column);
      rangeTable(ranges[i]);
      calls(function, ranges, static_cast<int>(i));
      out_ += "  .byte 0\n";
    }
  }

  // Counted from the start of the program.
  void rangeTable(const std::vector<Range>& ranges) {
    ranges_ += std::format("{}:\n", local("ranges", tables_++));
    for (const Range& range : ranges) {
      ranges_ += std::format("  .quad {0} - {2}, {1} - {2}\n", range.from, range.to, begin());
    }
    ranges_ += "  .quad 0, 0\n";
  }

  // Their numbers count from 1, because 0 means that there are no more.
  void kinds() {
    int number = 0;
    for (const KindInfo& kind : kKinds) {
      out_ += std::format("  .uleb128 {}, {}\n  .byte {}\n", ++number, static_cast<int>(kind.tag),
                          kind.canContainOthers ? 1 : 0);
      for (auto [attribute, form] : kind.attributes) {
        out_ += std::format("  .uleb128 {}, {}\n", static_cast<int>(attribute),
                            static_cast<int>(form));
      }
      out_ += "  .uleb128 0, 0\n";
    }
    out_ += "  .byte 0\n";
  }

  void entry(Kind kind) { out_ += std::format("  .uleb128 {}\n", static_cast<int>(kind) + 1); }
  void text(const std::string& value) { out_ += std::format("  .asciz {}\n", quoted(value)); }
  void place(const ir::Function& function) {
    out_ += std::format("  .uleb128 {}, {}\n", fileNumber(function.source->file),
                        std::max(function.loc.line, 0));
  }

  // Where something is in another section of debug information. On macOS every section of
  // one assembly file starts at 0, and a tool that knows about files joins them later.
  void offsetOf(const std::string& label) {
    out_ += isMacOS() ? std::format("  .long {} - {}\n", label, local("ranges_start", 0))
                      : std::format("  .long {}\n", label);
  }

  void write(const std::string& directory) {
    std::string functions = std::move(out_);
    out_ = section("line") + local("lines", 0) + ":\n";
    out_ += section("abbrev") + local("kinds", 0) + ":\n";
    kinds();
    out_ += section("info") + local("info", 0) + ":\n";
    out_ += std::format("  .long {} - {}\n{}:\n  .short 4\n", local("info_end", 0),
                        local("info_start", 0), local("info_start", 0));
    out_ += isMacOS() ? "  .long 0\n" : std::format("  .long {}\n", local("kinds", 0));
    out_ += "  .byte 8\n";
    entry(Program);
    text("loonie");
    out_ += std::format("  .short {}\n", kLanguage);
    text(module_.functions[module_.entry]->source->name);
    text(directory);
    out_ += isMacOS() ? "  .long 0\n" : std::format("  .long {}\n", local("lines", 0));
    out_ += std::format("  .quad {0}, {0}_end - {0}\n", begin());
    for (int callee : inlined_) {
      out_ += local("inlined", callee) + ":\n";
      entry(InlinedFunction);
      text(module_.functions[callee]->name);
      place(*module_.functions[callee]);
      out_ += "  .byte 1\n";
    }
    out_ += functions + "  .byte 0\n" + local("info_end", 0) + ":\n";
    out_ += section("ranges") + local("ranges_start", 0) + ":\n" + ranges_;
    listing_.data += out_;
  }

  bool isMacOS() const { return target_.system == Target::System::MacOS; }
  std::string begin() const { return std::string(target_.symbolPrefix()) + "loonie_text"; }
  std::string section(std::string_view name) const {
    return isMacOS() ? std::format("  .section __DWARF,__debug_{},regular,debug\n", name)
                     : std::format("  .section .debug_{},\"\",%progbits\n", name);
  }
  std::string local(std::string_view kind, int number) const {
    return std::format("{}debug_{}_{}", isMacOS() ? "L" : ".L", kind, number);
  }

  Listing& listing_;
  const ir::Module& module_;
  const Target& target_;
  std::vector<int> files_;  // Source::file, in the order of their numbers in DWARF
  std::string names_;
  std::string out_, ranges_;  // the sections
  std::set<int> inlined_;     // functions that have been inlined at least once
  int labels_ = 0;
  int tables_ = 0;
};

}  // namespace

void addDebugInfo(Listing& listing, const ir::Module& module, const Target& target,
                  const std::string& directory) {
  DebugWriter(listing, module, target).run(directory);
}

}  // namespace loonie::native
