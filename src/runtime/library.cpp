// Calls of the functions in library.h. This is a file of its own so that a program that
// calls none of them is linked without the library.
#include "library.h"

#include <array>
#include <bit>
#include <cstdlib>
#include <stdexcept>

#include "runtime/objects.h"
#include "runtime/output.h"
#include "runtime/trace.h"

namespace loonie::runtime {
namespace {

using Bits = uint64_t;
static_assert(kMaxLibraryArguments == 4);  // the entries below take that many

Library& library() {
  static Library library{.heap = programHeap(),
                         .write = runtime::write,
                         .flush = runtime::flush,
                         .arguments = programArguments()};
  return library;
}

// `frame` is the frame of the entry. No exception may pass through compiled code.
Value call(int64_t number, std::array<Bits, kMaxLibraryArguments> bits, const void* frame) {
  auto args = std::bit_cast<std::array<Value, kMaxLibraryArguments>>(bits);
  try {
    return libraryFunctions()[static_cast<size_t>(number)].run(library(), args.data());
  } catch (const ProgramExit& exit) {
    flush();
    std::_Exit(exit.code);
  } catch (const std::runtime_error& error) {
    fail(error.what(), frame);
  }
}

}  // namespace
}  // namespace loonie::runtime

using loonie::runtime::Bits;
using loonie::runtime::call;

extern "C" {

int64_t loonie_library_int(int64_t number, Bits a, Bits b, Bits c, Bits d) {
  return call(number, {a, b, c, d}, __builtin_frame_address(0)).asInt();
}

double loonie_library_float(int64_t number, Bits a, Bits b, Bits c, Bits d) {
  return call(number, {a, b, c, d}, __builtin_frame_address(0)).asFloat();
}

loonie::Object* loonie_library_ref(int64_t number, Bits a, Bits b, Bits c, Bits d) {
  return call(number, {a, b, c, d}, __builtin_frame_address(0)).asRef();
}

}  // extern "C"
