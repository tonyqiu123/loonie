// Natural loops: a header block, and the blocks that can get back to it without
// leaving the part of the function that the header dominates.
#pragma once

#include <memory>
#include <unordered_map>
#include <vector>

#include "ir/dominators.h"
#include "ir/ir.h"

namespace loonie::ir {

struct Loop {
  Block* header;
  std::vector<Block*> blocks;  // the header first, blocks of inner loops included
  Loop* parent = nullptr;      // the next loop around this one
  int depth = 1;
};

class Loops {
 public:
  Loops(const Function& function, const Dominators& dominators);

  // Inner loops come before the loops around them.
  const std::vector<std::unique_ptr<Loop>>& all() const { return loops_; }

  // The innermost loop that `block` is in, or null.
  Loop* of(const Block* block) const {
    auto found = innermost_.find(block);
    return found == innermost_.end() ? nullptr : found->second;
  }
  int depth(const Block* block) const { return of(block) ? of(block)->depth : 0; }
  bool contains(const Loop* loop, const Block* block) const;

 private:
  std::vector<std::unique_ptr<Loop>> loops_;
  std::unordered_map<const Block*, Loop*> innermost_;
};

}  // namespace loonie::ir
