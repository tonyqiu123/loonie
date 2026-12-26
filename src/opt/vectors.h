// Loop vectorization: calculates several rounds of a loop at once.
#pragma once

#include "ir/ir.h"
#include "opt/pipeline.h"

namespace loonie::opt {

// A loop like `for i in 0..n { y[i] = y[i] + a * x[i]; }` treats neighbouring numbers alike. This
// puts a second version in front of it, which does four rounds at a time and checks no index:
// how far it can go is computed before it starts, from the lengths of the arrays. The old loop
// follows for the rest, if there is one. So the error for an index that is out of range still comes
// from there.
//
// C needs a promise that `x` and `y` do not overlap. Here two arrays are the same one or have
// nothing in common, so one comparison settles it, and only if the two are not indexed alike.
//
// It also adds up ints, and finds the largest or smallest number. Products of ints are added up one
// by one, but in four sums. Floats have to be added in the order of the program, because each
// addition rounds.
//
// A choice as in `if x > limit { n += 1; }` is not a problem: all rounds compute both ways, and a
// comparison gives a mask that picks the right one. A store has to happen in every round, or the
// round has read the item before: `if x < y[i] { y[i] = x; }` writes the old one if x is not less.
// Where the numbers do not come in pairs, the store keeps its condition.
void vectorizeLoops(ir::Function& function, const PassOptions& options);

}  // namespace loonie::opt
