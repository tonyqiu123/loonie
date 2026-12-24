#include "library.h"

#include "prelude.h"
#include "test.h"

using namespace loonie;

// The table and the declarations have to fit together. The checker refuses a declaration
// without a function, and this finds a function that nobody can call.
TEST(library_declares_every_function) {
  for (const LibraryFunction& function : libraryFunctions()) {
    std::string start = "extern fn " + std::string(function.name) + "(";
    if (kPrelude.find(start) == std::string_view::npos) {
      throw std::runtime_error("no declaration for " + std::string(function.name));
    }
  }
}
