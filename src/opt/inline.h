// Function inlining.
#pragma once

#include "ir/ir.h"

namespace loonie::opt {

// Replaces calls by the body of the function, if that is small or used only here.
// Also handles calls through a closure when it is known which function it holds, so
// that passing a function to another function can end up costing nothing. Stack traces
// still show the inlined calls, see ir::InlineSite.
void inlineCalls(ir::Module& module);

}  // namespace loonie::opt
