// Lowering: turns the typed tree into IR.
#pragma once

#include <memory>

#include "ir/ir.h"
#include "tree.h"

namespace loonie::ir {

// The result still uses local variables (LocalGet and LocalSet); promoteLocals in
// opt/mem2reg.h turns it into SSA form. Throws CompileError for language features
// that the native back end does not support yet. `file` is the one that starts. For a debugger,
// closures get variables for what they have captured.
std::unique_ptr<Module> lower(const loonie::Block& script, const Sources& sources, int file,
                              bool forDebugger = false);

}  // namespace loonie::ir
