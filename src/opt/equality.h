// String equality: compares a string with a literal in place, without a call.
#pragma once

#include "ir/ir.h"

namespace loonie::opt {

// Most comparisons with a literal, as in `match word { "if" => ..., "while" => ... }`, fail, and
// nearly always the length is enough to know that. So this tests the length first, then the
// bytes of a short literal one by one. Only for a longer one of the right length it still calls
// the runtime. Two variables are left alone: those are often equal, like the keys of a map.
void compareInPlace(ir::Function& function);

}  // namespace loonie::opt
