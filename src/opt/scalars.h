// Scalar replacement: an object that never leaves the function does not have to exist.
#pragma once

#include "ir/ir.h"

namespace loonie::opt {

// Replaces structs, enums and shared variables by their contents, if nothing but reads
// and writes in this function ever uses them. That is where escape analysis pays off:
// after inlining, most small values that functions return are like this.
void replaceObjects(ir::Function& function);

}  // namespace loonie::opt
