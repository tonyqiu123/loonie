// Decides where in its cache line a loop starts.
#pragma once

#include <vector>

#include "ir/ir.h"

namespace loonie::native {

// Puts directives for the assembler in front of the inner loops of a function for x86-64.
void placeLoops(std::vector<ir::Line>& lines);

}  // namespace loonie::native
