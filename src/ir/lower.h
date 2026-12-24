// Lowering: turns the checked syntax tree into IR.
#pragma once

#include <memory>

#include "ast.h"
#include "ir/ir.h"

namespace loonie::ir {

// The result still uses local variables (LocalGet and LocalSet); promoteLocals in
// opt/mem2reg.h turns it into SSA form. Throws CompileError for language features
// that the native back end does not support yet.
std::unique_ptr<Module> lower(const loonie::Block& script, std::shared_ptr<const Source> source);

}  // namespace loonie::ir
