// Loop rotation: the test of a loop moves from its start to its end.
#pragma once

#include "ir/ir.h"

namespace loonie::opt {

// Turns `while (test) { body }` into `if (test) { do { body } while (test); }`. That is one
// jump less in every round, and work that is moved out of the loop later only runs if the
// body does. The loops of the language are built this way from the start. This pass is for
// loops that show their test only now, such as `while true { if done { break; } ... }` and
// those that were a recursion.
void rotateLoops(ir::Function& function);

}  // namespace loonie::opt
