// Tells an array that has to grow how many items are still to come.
#pragma once

#include "ir/ir.h"

namespace loonie::opt {

// `for i in 0..n { push(row, 0.0); }` makes a small array first, and then copies it into one of
// twice the size again and again. But when it runs out of room, the loop knows how many rounds are
// left. So the call that makes room gets that number, if every round pushes.
void expectPushes(ir::Function& function);

}  // namespace loonie::opt
