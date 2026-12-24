// Debug information for `loonie build -g`: which line of the source each instruction comes
// from, and which calls have been inlined where. Debuggers and profilers read it.
#pragma once

#include <string>

#include "ir/ir.h"
#include "native/emit.h"

namespace loonie::native {

// Adds it to a program that `generate` made from the same module, in the DWARF 4 format.
// The names of the source files count from `directory`. Variables are not described: a
// debugger can stop at a line and show the calls that led there, but it knows no values.
void addDebugInfo(Listing& listing, const ir::Module& module, const Target& target,
                  const std::string& directory);

}  // namespace loonie::native
