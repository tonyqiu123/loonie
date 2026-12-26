// Keeps what one round of a loop has computed, read or written, if the next one needs it again.
#pragma once

#include "ir/ir.h"

namespace loonie::opt {

// `row[j + 1] = row[j] + x` writes what the next round reads. Through memory that takes several
// cycles, and every round has to wait for the one before. In `a[i] + a[i + 1]`, a round reads what
// the last one has read already, and the test of `while x * x < limit` computes a product that the
// round behind it may need as well. In all these cases the value stays in a register now. For the
// first round, it is computed in front of the loop.
void reuseLastRound(ir::Function& function);

}  // namespace loonie::opt
