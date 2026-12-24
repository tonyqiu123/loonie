#include "library.h"

#include <algorithm>

#include "standard_library.h"
#include "test.h"

using namespace loonie;

// The table and the declarations have to fit together. The checker refuses a declaration
// without a function, and this finds a function that nobody can call.
TEST(library_declares_every_function) {
  for (const LibraryFunction& function : libraryFunctions()) {
    std::string start = "extern fn " + std::string(function.name) + "(";
    bool isDeclared = std::ranges::any_of(standardFiles(), [&](const StandardFile& file) {
      return file.text.find(start) != std::string_view::npos;
    });
    if (!isDeclared) {
      throw std::runtime_error("no declaration for " + std::string(function.name));
    }
  }
}
