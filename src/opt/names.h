// Whether two values can be names for the same object.
#pragma once

#include <set>
#include <utility>

#include "ir/dominators.h"
#include "ir/ir.h"

namespace loonie::opt {

// Whether this makes an array that nobody has seen before.
bool isNewArray(const ir::Instr& instr);

class Names {
 public:
  explicit Names(const ir::Dominators& dominators) : dominators_(dominators) {}

  // Whether these are never the same object while both have a value. False if that is not known.
  bool areDifferent(const ir::Instr* a, const ir::Instr* b) const {
    std::set<std::pair<const ir::Instr*, const ir::Instr*>> assumed;
    return areDifferent(a, b, assumed);
  }

 private:
  using Pairs = std::set<std::pair<const ir::Instr*, const ir::Instr*>>;
  bool areDifferent(const ir::Instr* a, const ir::Instr* b, Pairs& assumed) const;
  bool isBefore(const ir::Instr& a, const ir::Instr& b) const;

  const ir::Dominators& dominators_;
};

}  // namespace loonie::opt
