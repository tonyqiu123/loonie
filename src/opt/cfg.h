// Cleans up the control flow graph.
#pragma once

#include "ir/ir.h"

namespace loonie::opt {

// Turns branches with a known outcome into jumps, drops code that cannot be reached,
// joins blocks that always follow each other, and skips blocks that only jump on.
void simplifyCfg(ir::Function& function);

// Gives every loop a block in front of it that goes nowhere else.
void addPreheaders(ir::Function& function);

}  // namespace loonie::opt
