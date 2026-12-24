// Removes checks that cannot fail.
#pragma once

#include "ir/ir.h"

namespace loonie::opt {

// Most of all the bounds checks of loops that stay inside an array. See facts.h for
// how that is proved.
void removeChecks(ir::Function& function);

}  // namespace loonie::opt
