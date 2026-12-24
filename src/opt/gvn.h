// Global value numbering: computes nothing twice.
#pragma once

#include "ir/ir.h"

namespace loonie::opt {

// If an instruction repeats one that has certainly run before, uses that result
// instead. This covers checks, which then happen once, and reads from memory, as long
// as nothing in between can have written there. A read also gets the value of a write
// or of a new object directly. Simplifies single instructions on the way.
void numberValues(ir::Function& function);

}  // namespace loonie::opt
