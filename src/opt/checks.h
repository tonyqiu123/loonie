// Removes checks that cannot fail.
#pragma once

#include "ir/ir.h"

namespace loonie::opt {

// Most of all the bounds checks of loops that stay inside an array. See facts.h for
// how that is proved.
void removeChecks(ir::Function& function);

// Lets everything use the operand of a check directly and not its result. This gives up
// the protection against moving a use in front of its check, so nothing may move any
// more. In return a checked value does not need a second register.
void bypassChecks(ir::Function& function);

}  // namespace loonie::opt
