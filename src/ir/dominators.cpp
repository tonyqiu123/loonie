#include "ir/dominators.h"

#include <algorithm>

namespace loonie::ir {

// The algorithm of Cooper, Harvey and Kennedy: "A Simple, Fast Dominance Algorithm".
// The blocks are in reverse postorder, so a block's index is larger than the index
// of its dominator, and walking up the tree means going to smaller indexes.
Dominators::Dominators(const Function& function) {
  size_t count = function.blocks.size();
  for (size_t i = 0; i < count; ++i) index_[function.blocks[i].get()] = static_cast<int>(i);

  std::vector<int> parent(count, -1);
  parent[0] = 0;
  auto commonAncestor = [&](int a, int b) {
    while (a != b) {
      while (a > b) a = parent[a];
      while (b > a) b = parent[b];
    }
    return a;
  };
  bool changed = true;
  while (changed) {
    changed = false;
    for (size_t i = 1; i < count; ++i) {
      int best = -1;
      for (const Block* pred : function.blocks[i]->preds) {
        int p = index(pred);
        if (parent[p] < 0) continue;  // not reached yet in this first round
        best = best < 0 ? p : commonAncestor(best, p);
      }
      if (best != parent[i]) {
        parent[i] = best;
        changed = true;
      }
    }
  }

  parent_.resize(count);
  children_.resize(count);
  frontier_.resize(count);
  for (size_t i = 1; i < count; ++i) {
    parent_[i] = function.blocks[parent[i]].get();
    children_[parent[i]].push_back(function.blocks[i].get());
  }

  // Only a block with several predecessors can be in a frontier. It is in the
  // frontier of every block on the way from a predecessor up to its own dominator.
  for (size_t i = 0; i < count; ++i) {
    Block* block = function.blocks[i].get();
    if (block->preds.size() < 2) continue;
    for (const Block* pred : block->preds) {
      for (int at = index(pred); at != parent[i]; at = parent[at]) {
        if (std::ranges::find(frontier_[at], block) == frontier_[at].end()) {
          frontier_[at].push_back(block);
        }
        if (at == 0) break;
      }
    }
  }

  enter_.resize(count);
  leave_.resize(count);
  int clock = 0;
  std::vector<std::pair<int, size_t>> stack = {{0, 0}};
  while (!stack.empty()) {
    auto& [at, next] = stack.back();
    if (next == 0) enter_[at] = clock++;
    if (next == children_[at].size()) {
      leave_[at] = clock++;
      stack.pop_back();
    } else {
      stack.push_back({index(children_[at][next++]), 0});
    }
  }
}

}  // namespace loonie::ir
