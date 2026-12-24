// The builtin functions in the words of the language. Most of them take several types, which
// no declaration can say, so there is none to show.
#pragma once

#include <string_view>

namespace loonie::lsp {

struct BuiltinHelp {
  std::string_view name;
  std::string_view signature;
  std::string_view comment;
};

inline constexpr BuiltinHelp kBuiltinHelp[] = {
    {"print", "fn print(values, ...)",
     "Writes the values with a space between them, and ends the line."},
    {"len", "fn len(items) -> int",
     "How many items an array has, or how many bytes a string. For other types it calls their "
     "method `size(self)`."},
    {"push", "fn push<T>(items: [T], item: T)", "Adds an item at the end."},
    {"pop", "fn pop<T>(items: [T]) -> T",
     "Takes the last item out of the array. It is an error at run time if there is none."},
    {"str", "fn str(value) -> string", "The value as `print` writes it."},
    {"int", "fn int(value) -> int",
     "A float without the digits after its point, the number of a char, or the position of a "
     "variant in its enum."},
    {"float", "fn float(value: int) -> float", "The same number as a float."},
    {"char", "fn char(number: int) -> char", "The char with this number, from 0 to 255."},
    {"sqrt", "fn sqrt(x: float) -> float", "The square root."},
    {"clock", "fn clock() -> float",
     "Seconds since some moment in the past. Only the time between two calls means something."},
};

constexpr const BuiltinHelp* helpFor(std::string_view name) {
  for (const BuiltinHelp& help : kBuiltinHelp) {
    if (help.name == name) return &help;
  }
  return nullptr;
}

}  // namespace loonie::lsp
