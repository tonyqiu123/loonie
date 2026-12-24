// The formatter behind `loonie fmt`.
#pragma once

#include <string>

#include "source.h"

namespace loonie {

// Returns the program in the standard style. It may only change white space and the
// comma before a closing bracket, and it checks that before it returns. Throws
// CompileError if the program has a syntax error.
std::string format(const Source& source);

}  // namespace loonie
