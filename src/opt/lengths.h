// Keeps the lengths of arrays in registers while a loop pushes and pops.
#pragma once

#include "ir/ir.h"

namespace loonie::opt {

// Each push reads the length of the array and writes the next one. If that goes through memory,
// a round has to wait for the store of the one before, which takes several cycles. So the loop
// changes a variable, and the array gets its length back where somebody could look at it: behind
// the loop, and before the array grows.
void keepLengths(ir::Function& function);

}  // namespace loonie::opt
