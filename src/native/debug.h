// Debug information for `loonie build -g`: which line of the source each instruction comes
// from, and which calls have been inlined where. Debuggers and profilers read it.
#pragma once

#include <string>

#include "ir/ir.h"
#include "native/emit.h"

namespace loonie::native {

// Adds it to a program that `generate` made from the same module, in the DWARF 4 format.
// The names of the source files count from `directory`. The variables of a function are only
// described if they are still there, see PassOptions::keepVariables.
void addDebugInfo(Listing& listing, const ir::Module& module, const Target& target,
                  const std::string& directory);

}  // namespace loonie::native
