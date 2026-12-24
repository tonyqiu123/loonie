// Functions that Loonie code cannot provide itself, because they need the operating
// system or the C++ library. std/ declares them with their types, as in
// `extern fn assert(condition: bool);`, and the VM and compiled programs both call them here.
#pragma once

#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "heap.h"

namespace loonie {

// What the functions work with.
struct Library {
  Heap& heap;
  // Where the output of print goes, too.
  std::function<void(std::string_view)> write;
  std::function<void()> flush;
  std::vector<std::string> arguments = {};
  std::string error = {};  // of the last function of std/io.loonie that can fail, or empty
};

// Thrown by exit(). It ends the program without an error message.
struct ProgramExit { int code; };

constexpr size_t kMaxLibraryArguments = 4;

struct LibraryFunction {
  std::string_view name;
  // Throws std::runtime_error to stop the program. The rule for memory: a function
  // allocates at most once, because the collector sees `args` but no new object.
  Value (*run)(Library& library, const Value* args);
  bool neverReturns = false;
};

// The ones for std/io.loonie and std/time.loonie, in library_io.cpp.
namespace io {
Value error(Library& library, const Value* args);
Value readFile(Library& library, const Value* args);
Value writeFile(Library& library, const Value* args);
Value readLine(Library& library, const Value* args);
Value argument(Library& library, const Value* args);
Value write(Library& library, const Value* args);
Value exit(Library& library, const Value* args);
Value now(Library& library, const Value* args);
}  // namespace io

// The compiler refers to a function by its place in this list.
std::span<const LibraryFunction> libraryFunctions();
// -1 if there is none with this name.
int libraryNumber(std::string_view name);

}  // namespace loonie
