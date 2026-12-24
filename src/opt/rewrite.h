// Helpers that the optimization passes share.
#pragma once

#include <vector>

#include "ir/ir.h"

namespace loonie::opt {

// Collects "use this value instead of that one" and applies all of it in one sweep.
class Replacements {
 public:
  explicit Replacements(ir::Function& function) : function_(function) {}

  void replace(ir::Instr* from, ir::Instr* to);

  // Follows the chain if the replacement was itself replaced.
  ir::Instr* find(ir::Instr* instr);
  bool empty() const { return to_.empty(); }

  // Rewrites every operand and removes the replaced instructions from their blocks.
  void apply();

 private:
  ir::Function& function_;
  std::vector<ir::Instr*> to_;  // by Instr::id
};

}  // namespace loonie::opt
