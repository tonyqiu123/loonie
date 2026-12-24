// Turns local variables into SSA values.
#pragma once

#include "ir/ir.h"

namespace loonie::opt {

// Removes every LocalGet and LocalSet. Where different values of a variable meet, a
// phi merges them. The back end needs this pass, so it runs at every level.
void promoteLocals(ir::Function& function);

}  // namespace loonie::opt
