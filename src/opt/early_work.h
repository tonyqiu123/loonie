// Does what does not have to wait for a division or a root before it.
#pragma once

#include "ir/ir.h"
#include "opt/pipeline.h"

namespace loonie::opt {

// A division or a root takes several times as long as a product, and only one part of the
// processor can do it. Here only the last product needs it:
//
//   let mag = dt / (squared * sqrt(squared));
//   a.vx = a.vx - dx * b.mass * mag;
//
// A processor starts instructions as soon as their operands are there, so the order should not
// matter. It does: with the products in front of the root, the same instructions take 8% less time
// in `nbody` on a Neoverse N2 and 7% on a V3. So this pass moves them there, with the loads that
// they need. Five other programs with roots and divisions changed by -2.4 to +1.6%. On x86-64
// `nbody` did not get faster, so nothing moves there.
void workBeforeDivisions(ir::Function& function, const PassOptions& options);

}  // namespace loonie::opt
