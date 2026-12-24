// Prints the syntax tree as text, one line for each node.
#pragma once

#include <string>

#include "syntax/syntax.h"

namespace loonie::syntax {

// Such as "Binary + 1:9+1 1:7-1:12": the kind, what is special about this one, the place
// where errors point as line:column+length, and from where to where it goes.
std::string dump(const Block& program);

}  // namespace loonie::syntax
