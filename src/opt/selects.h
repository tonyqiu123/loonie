// If-conversion: small choices without a jump.
#pragma once

#include "ir/ir.h"

namespace loonie::opt {

// Looks for branches whose two ways meet again at once and differ only in a value or two, as
// in `if x > limit { x = limit; }`. Both ways are computed and a select picks the result.
// That is much faster when the processor cannot guess the branch, and a little slower when it
// can: then everything after the branch no longer waits for the comparison.
void convertBranches(ir::Function& function);

}  // namespace loonie::opt
