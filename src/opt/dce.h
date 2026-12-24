// Dead code elimination.
#pragma once

#include "ir/ir.h"

namespace loonie::opt {

// Drops every instruction whose result nobody needs and that has no other effect.
void removeDeadInstructions(ir::Function& function);

}  // namespace loonie::opt
