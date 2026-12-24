// The stack that a compiled program runs on.
#pragma once

namespace loonie::runtime {

// Runs `body` on a stack of its own and waits for it. If the program needs more than
// that, it stops with a "stack overflow" error.
void runOnOwnStack(void (*body)());

}  // namespace loonie::runtime
