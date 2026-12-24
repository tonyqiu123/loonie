// Instruction selection: turns SSA IR into machine-level IR with virtual registers.
#pragma once

#include "native/mir.h"

namespace loonie::native {

// The label of a Loonie function in the generated assembly.
std::string symbolOf(const ir::Function& function);

MFunction select(const ir::Function& function, const Target& target);

}  // namespace loonie::native
