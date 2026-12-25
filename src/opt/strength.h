// Strength reduction: cheaper instructions for multiplication and division by constants.
#pragma once

#include <optional>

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

// The same for x from 0 to `highest`: x / divisor is x * multiplier, shifted right by `shift`. The
// product fits into 64 bits and the multiplier into 31, so this needs neither the high half of a
// product nor a long constant. Null if there is no such multiplier, or for a power of two.
std::optional<Inverse> shortInverseOf(int64_t divisor, int64_t highest);

}  // namespace loonie::opt
