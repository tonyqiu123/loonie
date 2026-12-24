// Turns recursion at the end of a function into a loop.
#pragma once

#include "ir/ir.h"

namespace loonie::opt {

// `return f(x);` inside of f starts f again with other arguments, so it becomes a jump. The
// same goes for `return g + f(x);`: a loop variable adds up all the g, and whoever returns a
// value adds that to it. With a sum, all calls of f have to go this way.
//
// The frames of these calls would be missing in a stack trace, so this is only done to
// functions that cannot stop with an error. One error is left, a recursion without an end. It
// must not become a loop without an end, so after some rounds there is a real call again.
// That uses up the stack as well, only more slowly.
void loopRecursion(ir::Function& function);

}  // namespace loonie::opt
