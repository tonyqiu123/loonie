// Functions that Loonie code cannot provide itself, because they need the operating
// system or the C++ library. std/ declares them with their types, as in
// `extern fn assert(condition: bool);`, and the VM and compiled programs both call them here.
#pragma once

#include <span>
#include <string_view>

#include "heap.h"

namespace loonie {

// What the functions work with.
struct Library {
  Heap& heap;
};

constexpr size_t kMaxLibraryArguments = 4;

struct LibraryFunction {
  std::string_view name;
  // Throws std::runtime_error to stop the program. The rule for memory: a function
  // allocates at most once, because the collector sees `args` but no new object.
  Value (*run)(Library& library, const Value* args);
  bool neverReturns = false;
};

// The compiler refers to a function by its place in this list.
std::span<const LibraryFunction> libraryFunctions();
// -1 if there is none with this name.
int libraryNumber(std::string_view name);

}  // namespace loonie
