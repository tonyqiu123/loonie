// Algebra on single instructions.
#pragma once

#include <functional>

#include "ir/ir.h"

namespace loonie::opt {

// Makes a constant in front of the instruction that is being looked at.
using MakeConst = std::function<ir::Instr*(ir::Ty, int64_t)>;

// Returns a value that `instr` always equals, or null. May also change `instr` into
// a simpler form of the same value. Never does anything to a float that could change
// one bit of the result.
ir::Instr* simplify(ir::Instr& instr, const MakeConst& makeConst);

// Whether this reference can never be null.
bool isNeverNull(const ir::Instr* instr);

}  // namespace loonie::opt
