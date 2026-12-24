// Lets functions return early without a stack frame.
#pragma once

#include "native/mir.h"

namespace loonie::native {

// Many functions begin with a test and return at once if there is nothing to do, above all
// recursive ones: every second call of a naive `fib` only returns `n`. Such a call should not
// pay for the frame that the rest of the function needs. Compilers know this as
// shrink-wrapping (Chow, 1988).
//
// Marks the blocks that run in front of the frame: they need none themselves, and the function
// can return from them. A value that the rest reads as well gets a second register there. In
// a single one, it would have to be in a register that survives calls, and the function has to
// save that one before it may use it. Runs before the registers are allocated.
void separateEarlyExit(MFunction& function);

// Runs after that. If registers ran out, the marked blocks can need the frame after all. Then
// the function gets it at its start.
void checkEarlyExit(MFunction& function);

}  // namespace loonie::native
