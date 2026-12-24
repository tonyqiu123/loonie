// The builtin functions that a program can call, as far as a table can describe
// them. calls.cpp has the types.
#pragma once

#include <string_view>

#include "tree.h"

namespace loonie {

struct BuiltinInfo {
  Builtin id;
  size_t arity;  // for print, the smallest number of arguments
};

inline constexpr BuiltinInfo kBuiltins[] = {
    {Builtin::Print, 1}, {Builtin::Len, 1},   {Builtin::Push, 2},
    {Builtin::Pop, 1},   {Builtin::Str, 1},   {Builtin::Int, 1},
    {Builtin::Float, 1}, {Builtin::Char, 1},  {Builtin::Sqrt, 1},
    {Builtin::Clock, 0},
};

inline const BuiltinInfo* builtinNamed(std::string_view name) {
  for (const BuiltinInfo& builtin : kBuiltins) {
    if (spelling(builtin.id) == name) return &builtin;
  }
  return nullptr;
}

}  // namespace loonie
