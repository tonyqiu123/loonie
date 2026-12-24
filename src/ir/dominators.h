// Dominators and natural loops. Block A dominates block B if every path from the
// entry to B goes through A.
#pragma once

#include <unordered_map>
#include <vector>

#include "ir/ir.h"

namespace loonie::ir {

// Needs a function without unreachable blocks, in the order that
// Function::removeUnreachable leaves them.
class Dominators {
 public:
  explicit Dominators(const Function& function);

  Block* immediate(const Block* block) const { return parent_[index(block)]; }
  const std::vector<Block*>& children(const Block* block) const { return children_[index(block)]; }
  bool dominates(const Block* a, const Block* b) const {
    int i = index(a), j = index(b);
    return enter_[i] <= enter_[j] && leave_[j] <= leave_[i];
  }

  // The blocks where the dominance of `block` ends: the places where a value that
  // it defines may have to be merged with others by a phi.
  const std::vector<Block*>& frontier(const Block* block) const { return frontier_[index(block)]; }

 private:
  int index(const Block* block) const { return index_.at(block); }

  std::unordered_map<const Block*, int> index_;
  std::vector<Block*> parent_;
  std::vector<std::vector<Block*>> children_;
  std::vector<std::vector<Block*>> frontier_;
  std::vector<int> enter_, leave_;  // depth-first numbers in the dominator tree
};

}  // namespace loonie::ir
