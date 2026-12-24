#include "ir/loops.h"

namespace loonie::ir {

Loops::Loops(const Function& function, const Dominators& dominators) {
  // The headers of inner loops come later in reverse postorder than those of the
  // loops around them, so going backwards finds inner loops first.
  for (auto it = function.blocks.rbegin(); it != function.blocks.rend(); ++it) {
    Block* header = it->get();
    std::vector<Block*> work;
    for (Block* pred : header->preds) {
      if (dominators.dominates(header, pred)) work.push_back(pred);
    }
    if (work.empty()) continue;
    loops_.push_back(std::make_unique<Loop>(Loop{.header = header, .blocks = {header}}));
    Loop* loop = loops_.back().get();

    // Walk backwards from the ends of the loop until the header stops the walk. An
    // inner loop on the way counts as a whole.
    innermost_[header] = loop;
    while (!work.empty()) {
      Block* block = work.back();
      work.pop_back();
      Loop* outermost = of(block);
      while (outermost && outermost != loop && outermost->parent) outermost = outermost->parent;
      if (outermost == loop) continue;
      if (outermost) {
        outermost->parent = loop;
        loop->blocks.insert(loop->blocks.end(), outermost->blocks.begin(), outermost->blocks.end());
        for (Block* pred : outermost->header->preds) work.push_back(pred);
      } else {
        innermost_[block] = loop;
        loop->blocks.push_back(block);
        for (Block* pred : block->preds) work.push_back(pred);
      }
    }
  }
  for (auto loop = loops_.rbegin(); loop != loops_.rend(); ++loop) {
    if ((*loop)->parent) (*loop)->depth = (*loop)->parent->depth + 1;
  }
}

bool Loops::contains(const Loop* loop, const Block* block) const {
  const Loop* at = of(block);
  while (at && at != loop) at = at->parent;
  return at == loop;
}

}  // namespace loonie::ir
