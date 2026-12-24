// Optimizations on the typed tree, run between the checker and the back ends.
#pragma once

#include "tree.h"

namespace loonie {

// Computes operations on literals, and replaces variables that always hold one
// literal by that literal. In a REPL top-level variables are left alone, because
// a later line may assign to them.
void foldConstants(Block& program, bool repl);

// Removes statements after a return, break or continue, branches whose condition
// is a literal, and variables that constant folding has replaced everywhere.
void removeDeadCode(Block& program);

}  // namespace loonie
