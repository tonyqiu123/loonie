// Gives the values that a phi merges one name, so that they end up in one register.
#pragma once

#include "native/mir.h"

namespace loonie::native {

// After this, a virtual register can have more than one definition, but its lifetime is
// still a set of ranges and each definition begins a new one or replaces the value.
void coalescePhis(MFunction& function, const Target& target);

}  // namespace loonie::native
