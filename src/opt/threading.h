// Jump threading: who knows the outcome of a test already does not take it again.
#pragma once

#include "ir/ir.h"

namespace loonie::opt {

// Looks for blocks that only pick a way depending on where control comes from, such as the
// test whether a merged Option is Some. Each predecessor that settles the question goes
// straight to the target.
void threadJumps(ir::Function& function);

}  // namespace loonie::opt
