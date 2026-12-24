// Describes the types of a program to debuggers.
#pragma once

#include <string>
#include <vector>

#include "native/dwarf.h"
#include "types.h"

namespace loonie::native {

// A debugger shows what C programmers know: strings, arrays, structs, and enums with contents
// are pointers to a struct. The first two have a `length`.
class TypeWriter {
 public:
  explicit TypeWriter(dwarf::Writer& out) : out_(out) {}

  // The label of the entry for values of this type. write() writes it.
  std::string labelOf(const Type* type);

  // All types that somebody has asked for, and those that they contain.
  void write();

 private:
  void number(Type::Kind kind, const char* name, dwarf::Encoding encoding, int bytes);
  void enumeration(const Type& type);
  void object(const Type& type, const std::string& name);
  void variants(const Type& type, const std::string& name);

  void pointerTo(const std::string& label);
  void structure(const std::string& name, int64_t words);
  void member(const std::string& name, const std::string& type, int64_t offset);

  dwarf::Writer& out_;
  std::vector<const Type*> types_;  // by the number in the label
};

}  // namespace loonie::native
