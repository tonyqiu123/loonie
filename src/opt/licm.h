// Loop-invariant code motion.
#pragma once

#include "ir/ir.h"

namespace loonie::opt {

// Moves work out of loops if its result is the same in every round: arithmetic, reads
// from memory that the loop does not write, and checks that every round starts with.
void hoistInvariants(ir::Function& function);

}  // namespace loonie::opt
