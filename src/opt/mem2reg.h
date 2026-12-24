// Turns local variables into SSA values.
#pragma once

#include "ir/ir.h"

namespace loonie::opt {

// Removes every LocalGet and LocalSet. Where different values of a variable meet, a
// phi merges them. The back end needs this pass, so it runs at every level.
void promoteLocals(ir::Function& function);

// The same, but every LocalSet of a variable of the program stays, and so do the locals. Only
// for code that nothing optimizes: a debugger wants to see the variables.
void promoteAndKeepLocals(ir::Function& function);

}  // namespace loonie::opt
