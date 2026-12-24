// Strength reduction: cheaper instructions for multiplication and division by constants.
#pragma once

#include "ir/ir.h"

namespace loonie::opt {

// Powers of two become shifts. Any other constant divisor becomes a multiplication by
// its inverse, scaled to a whole number, which takes several times fewer cycles than a
// division.
void reduceStrength(ir::Function& function);

struct Inverse {
  int64_t multiplier;
  int shift;
};
// For a divisor of at least 2: x / divisor is the high half of x * multiplier (plus x if
// the multiplier has wrapped around to a negative number), shifted right by `shift`,
// plus 1 if x is negative. Henry S. Warren, Hacker's Delight, section 10-1.
Inverse inverseOf(int64_t divisor);

}  // namespace loonie::opt
