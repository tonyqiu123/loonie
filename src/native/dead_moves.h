// Removes moves into registers that nobody reads.
#pragma once

#include "native/mir.h"

namespace loonie::native {

// The register allocator connects the pieces of a split value at every edge, also on the ways
// that end or leave the register again before they come to a use. Works on real registers, after
// the allocation.
void removeDeadMoves(MFunction& function);

}  // namespace loonie::native
