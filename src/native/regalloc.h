// Register allocation: replaces virtual registers by real ones and stack slots.
#pragma once

#include "native/mir.h"

namespace loonie::native {

// Linear scan over live intervals in SSA form, with splitting: a value can be in a
// register for one part of its life and in its stack slot for another. Removes the
// phis. Based on Wimmer and Franz, "Linear Scan Register Allocation on SSA Form".
void allocateRegisters(MFunction& function, const Target& target);

}  // namespace loonie::native
