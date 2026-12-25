#include "library.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <limits>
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

Value find(Library&, const Value* args) {
  size_t place = text(args[0]).find(text(args[1]), static_cast<size_t>(args[2].asInt()));
  return Value::ofInt(place == std::string_view::npos ? -1 : static_cast<int64_t>(place));
}

// Changes the letters between `first` and `last` to those of the other case.
template <char first, char last>
Value changeCase(Library& library, const Value* args) {
  std::string changed(text(args[0]));
  for (char& c : changed) {
    if (c >= first && c <= last) c ^= 'a' ^ 'A';
  }
  return Value::ofRef(library.heap.newString(changed));
}

// strtod alone would also take spaces, "inf" and hexadecimal numbers.
Value toFloat(Library&, const Value* args) {
  std::string number(text(args[0]));
  constexpr double kNotANumber = std::numeric_limits<double>::quiet_NaN();
  bool isDecimal = number.find_first_not_of("0123456789.eE+-") == std::string::npos;
  if (number.empty() || !isDecimal) return Value::ofFloat(kNotANumber);
  char* end;
  double value = std::strtod(number.c_str(), &end);
  return Value::ofFloat(*end ? kNotANumber : value);
}

Value fixed(Library& library, const Value* args) {
  double value = args[0].asFloat();
  if (!std::isfinite(value)) return Value::ofRef(library.heap.newString(floatToString(value)));
  constexpr int kMostDigits = 1000;
  int digits = static_cast<int>(std::clamp<int64_t>(args[1].asInt(), 0, kMostDigits));
  char buffer[kMostDigits + std::numeric_limits<double>::max_exponent10 + 3];  // with "-", "."
  char* end = std::to_chars(buffer, std::end(buffer), value, std::chars_format::fixed, digits).ptr;
  return Value::ofRef(library.heap.newString({buffer, end}));
}

constexpr LibraryFunction kFunctions[] = {
    // std/prelude
    {.name = "assert", .run = assertTrue},
    {.name = "panic", .run = panic, .neverReturns = true},
    {.name = "_fixed", .run = fixed},
    {.name = "_find", .run = find},
    {.name = "_lower", .run = changeCase<'A', 'Z'>},
    {.name = "_upper", .run = changeCase<'a', 'z'>},
    {.name = "_toFloat", .run = toFloat},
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
    // std/io.loonie
    {.name = "_error", .run = io::error},
    {.name = "_readFile", .run = io::readFile},
    {.name = "_writeFile", .run = io::writeFile},
    {.name = "_readLine", .run = io::readLine},
    {.name = "_argument", .run = io::argument},
    {.name = "_write", .run = io::write},
    {.name = "exit", .run = io::exit, .neverReturns = true},
    // std/time.loonie
    {.name = "now", .run = io::now},
};

}  // namespace

std::span<const LibraryFunction> libraryFunctions() { return kFunctions; }

int libraryNumber(std::string_view name) {
  auto found = std::ranges::find(kFunctions, name, &LibraryFunction::name);
  return found == std::end(kFunctions) ? -1 : static_cast<int>(found - std::begin(kFunctions));
}

}  // namespace loonie
