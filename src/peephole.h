// Peephole pass: looks at neighbouring instructions and replaces short patterns
// with cheaper ones.
#pragma once

#include "bytecode.h"

namespace loonie {

void runPeephole(Proto& proto);

}  // namespace loonie
