// Where a reference may be null, so that nothing may read the object yet.
//
// In the program, a variable for an object always has one. But where a merged object may be
// missing, scalar replacement writes null for its fields, since the program tests before it reads.
// A pass that moves a read in front of that test has to ask here first.
#pragma once

#include <unordered_map>
#include <vector>

#include "ir/dominators.h"
#include "ir/ir.h"

namespace loonie::opt {

class Nulls {
 public:
  Nulls(const ir::Function& function, const ir::Dominators& dominators);

  // Whether the object may be missing at the end of `block`.
  bool canBeNull(const ir::Instr* object, const ir::Block* block) const;
  // Whether it may be missing anywhere. For passes that have changed the blocks since.
  bool isEverNull(const ir::Instr* object) const { return readers_.contains(object); }

 private:
  const ir::Dominators& dominators_;
  // Whoever reads the object, for each reference that is null sometimes. Where one of them has
  // been, there is an object.
  std::unordered_map<const ir::Instr*, std::vector<const ir::Instr*>> readers_;
};

}  // namespace loonie::opt
