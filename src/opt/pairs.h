// Calculating with two floats at a time.
#pragma once

#include "ir/ir.h"

namespace loonie::opt {

// A float register has room for two floats, and there are instructions that do the same to
// both. This pass uses them where a program treats two neighbouring fields alike:
//
//   a.x = a.x - dx * m;        a.(x, y) = a.(x, y) - pair(dx, dy) * pair(m, m)
//   a.y = a.y - dy * m;
//
// It starts at two such stores, or at a sum like `dx * dx + dy * dy`, and follows the
// operands for as long as both sides do the same. If that saves enough instructions, it is
// done. Each half is rounded like a float on its own, so not a single bit changes.
//
// Compilers know this as superword-level parallelism (Larsen and Amarasinghe, 2000).
void pairFloats(ir::Function& function);

}  // namespace loonie::opt
