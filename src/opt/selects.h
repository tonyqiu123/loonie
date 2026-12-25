// If-conversion: small choices without a jump.
#pragma once

#include "ir/ir.h"

namespace loonie::opt {

// A branch whose ways meet in `after`. Each way has one block of its own, or leads there directly.
struct Choice {
  ir::Block* after = nullptr;
  ir::Block* detours[2] = {};  // if the condition is true, and if it is false; or null
};
// `after` is null if the ways do not meet like that.
Choice findChoice(const ir::Block& block);

// Looks for branches whose two ways meet again at once and differ only in a value or two, as
// in `if x > limit { x = limit; }`. Both ways are computed and a select picks the result.
// That is much faster when the processor cannot guess the branch, and a little slower when it
// can: then everything after the branch no longer waits for the comparison.
void convertBranches(ir::Function& function);

}  // namespace loonie::opt
