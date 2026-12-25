// Counting bytes: looks at sixteen characters at once.
#pragma once

#include "ir/ir.h"

namespace loonie::opt {

// Loops like `for c in text { if c >= 'a' && c <= 'z' { n += 1; } }` do nothing but count. This
// puts a loop in front of them that compares sixteen bytes at a time, see opt/fast_loop.h.
//
// An `if` cannot send sixteen bytes to different places. So every condition becomes a mask, one
// byte for each round, and so does every block: the rounds that get there. A counter grows by the
// number of rounds that reach its `n += 1`.
void countBytes(ir::Function& function);

}  // namespace loonie::opt
