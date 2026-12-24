#include "library.h"

#include <algorithm>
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

constexpr LibraryFunction kFunctions[] = {
    {.name = "assert", .run = assertTrue},
    {.name = "panic", .run = panic, .neverReturns = true},
};

}  // namespace

std::span<const LibraryFunction> libraryFunctions() { return kFunctions; }

int libraryNumber(std::string_view name) {
  auto found = std::ranges::find(kFunctions, name, &LibraryFunction::name);
  return found == std::end(kFunctions) ? -1 : static_cast<int>(found - std::begin(kFunctions));
}

}  // namespace loonie
