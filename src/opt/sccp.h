// Sparse conditional constant propagation.
#pragma once

#include "ir/ir.h"

namespace loonie::opt {

// Finds values that are always the same number, assuming that code runs only if some
// branch can really lead to it. So it sees constants through loops and through
// branches that depend on other constants. Algorithm of Wegman and Zadeck.
void propagateConstants(ir::Function& function);

}  // namespace loonie::opt
