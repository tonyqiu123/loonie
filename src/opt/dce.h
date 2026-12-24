// Dead code elimination.
#pragma once

#include "ir/ir.h"

namespace loonie::opt {

// Drops every instruction whose result nobody needs and that has no other effect.
void removeDeadInstructions(ir::Function& function);

// Marks the functions that nothing calls any more, for example because their calls have all
// been inlined. They need no code.
void findUnusedFunctions(ir::Module& module);

}  // namespace loonie::opt
