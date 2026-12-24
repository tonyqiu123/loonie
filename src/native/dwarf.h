// The part of the DWARF 4 format that `loonie build -g` needs: a tree of entries, each with a
// kind that says what it describes and which values follow.
#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "native/mir.h"

namespace loonie::native::dwarf {

enum Kind {
  Program, Function, InlinedFunction, InlinedCall, VariableBlock, Parameter, Variable,
  NumberType, PointerType, AnyPointerType, StructType, Member, EnumType, Enumerator
};

// How a number type is meant.
enum Encoding { Boolean = 0x02, FloatNumber = 0x04, Signed = 0x05, Character = 0x08 };

// The steps of an expression that finds a variable.
using Expression = std::vector<uint8_t>;
Expression inFrame(int64_t offset);        // from the frame pointer
void follow(Expression& steps, int64_t offset);  // the reference found so far, to this far in
Expression framePointer(const Target& target);

// Writes entries as assembler text, value by value in the order that the kind has them.
class Writer {
 public:
  explicit Writer(const Target& target) : target_(target) {}

  void entry(Kind kind);
  void end() { line(".byte 0"); }  // of what the last entry contains that can contain others

  void line(std::string_view text) { ((out_ += "  ") += text) += '\n'; }
  void label(const std::string& name) { (out_ += name) += ":\n"; }
  void text(std::string_view value);
  void number(uint64_t value);
  void byte(int value);
  void expression(const Expression& steps);
  void address(const std::string& symbol, int64_t offset);  // an expression, too
  void reference(const std::string& label);                 // to another entry
  // Where something is in another section of debug information, which starts at `section`.
  void offset(const std::string& label, const std::string& section);
  // How many bytes of code are between two labels, to be written as a number.
  std::string distance(const std::string& from, const std::string& to);

  bool isMacOS() const { return target_.system == Target::System::MacOS; }
  // A label that only this file knows.
  std::string local(std::string_view name, int number) const;
  std::string startOf(std::string_view section) const;  // the line that begins it

  // Everything since the last time.
  std::string take() { return std::exchange(out_, {}); }

 private:
  const Target& target_;
  std::string out_;
  int distances_ = 0;
};

// The table that says which values an entry of each kind has.
std::string kindTable();

}  // namespace loonie::native::dwarf
