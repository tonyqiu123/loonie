#include "library.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <string>

namespace loonie {
namespace {

std::string_view text(Value value) { return value.as<StringObject>()->view(); }

Value panic(Library&, const Value* args) { throw std::runtime_error(std::string(text(args[0]))); }

Value assertTrue(Library&, const Value* args) {
  if (!args[0].asBool()) throw std::runtime_error("assertion failed");
  return Value();
}

template <double (*function)(double)>
Value math(Library&, const Value* args) {
  return Value::ofFloat(function(args[0].asFloat()));
}

template <double (*function)(double, double)>
Value math(Library&, const Value* args) {
  return Value::ofFloat(function(args[0].asFloat(), args[1].asFloat()));
}

constexpr LibraryFunction kFunctions[] = {
    // std/prelude.loonie
    {.name = "assert", .run = assertTrue},
    {.name = "panic", .run = panic, .neverReturns = true},
    // std/math.loonie
    {.name = "sin", .run = math<std::sin>},
    {.name = "cos", .run = math<std::cos>},
    {.name = "tan", .run = math<std::tan>},
    {.name = "asin", .run = math<std::asin>},
    {.name = "acos", .run = math<std::acos>},
    {.name = "atan2", .run = math<std::atan2>},
    {.name = "exp", .run = math<std::exp>},
    {.name = "log", .run = math<std::log>},
    {.name = "pow", .run = math<std::pow>},
    {.name = "floor", .run = math<std::floor>},
    {.name = "ceil", .run = math<std::ceil>},
};

}  // namespace

std::span<const LibraryFunction> libraryFunctions() { return kFunctions; }

int libraryNumber(std::string_view name) {
  auto found = std::ranges::find(kFunctions, name, &LibraryFunction::name);
  return found == std::end(kFunctions) ? -1 : static_cast<int>(found - std::begin(kFunctions));
}

}  // namespace loonie
