// Computes instructions at compile time. Every pass that folds constants uses this,
// and it uses the same arithmetic as the VM, so a folded result is never different.
#pragma once

#include <cstdint>
#include <optional>
#include <vector>

#include "ir/ir.h"

namespace loonie::opt {

// The result of `instr` if its operands have these values (64 bits each). Empty if it
// cannot be known, or if a guard would stop the program.
std::optional<int64_t> evaluate(const ir::Instr& instr, const std::vector<int64_t>& operands);

}  // namespace loonie::opt
