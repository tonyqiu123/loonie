// Proves things about ints: constant limits, and that one value is less than another.
#pragma once

#include <cstdint>
#include <set>
#include <unordered_map>
#include <vector>

#include "ir/dominators.h"
#include "ir/ir.h"

namespace loonie::opt {

// Everything here is worked out on demand, from the definition of a value and from the
// comparisons and checks that the program has passed on the way.
//
// Loops are handled by induction: to prove something about a phi, prove it for the
// value that comes in from the front, and then for the one that comes back, where it
// may be assumed for the round before. A proof may also use checks of earlier rounds,
// even if those are going to be removed: each step only relies on something that was
// already true at an earlier moment of the run.
class Facts {
 public:
  explicit Facts(const ir::Function& function);

  // A moment in the run of the program: right before an instruction, or on the way
  // from the end of a block to one of its successors.
  struct Point {
    const ir::Block* block;
    int index;  // in the block
    const ir::Block* next = nullptr;
  };
  Point before(const ir::Instr* instr) const;

  // The largest known constant that `value` is never below, and the smallest one that
  // it is never above.
  int64_t lowest(const ir::Instr* value, Point at);
  int64_t highest(const ir::Instr* value, Point at);

  // Whether value < length, where `length` is known not to be negative.
  bool isLess(const ir::Instr* value, const ir::Instr* length, Point at);

 private:
  // left + offset <= right, computed without overflow, holds from a point on, or only on
  // the way to `since.next`.
  struct Relation {
    const ir::Instr* left;
    const ir::Instr* right;
    int64_t offset;
    Point since;
  };

  void add(const ir::Instr* left, const ir::Instr* right, int64_t offset, Point since);
  void learnFromBranch(const ir::Block* block);
  void learnFromComparison(const ir::Instr* condition, bool outcome, Point since);
  bool holds(const Relation& relation, Point at) const;
  bool outOfTime();
  // On the way into the block of a phi, from its predecessor number `i`.
  Point edge(const ir::Instr* phi, size_t i) const;
  bool comesBack(const ir::Instr* phi, size_t i) const;  // from inside the loop
  int64_t lowestSoFar(const ir::Instr* value, Point at);
  int64_t highestSoFar(const ir::Instr* value, Point at);
  // Whether value + offset < limit, computed without overflow.
  bool isLess(const ir::Instr* value, int64_t offset, const ir::Instr* limit, Point at);
  // Runs `body` for every relation that has `value` on the left (or right) and holds.
  template <typename F>
  bool any(const std::unordered_map<const ir::Instr*, std::vector<Relation>>& map,
           const ir::Instr* value, Point at, F body) const;

  ir::Dominators dominators_;
  std::unordered_map<const ir::Instr*, int> position_;  // inside its block
  std::unordered_map<const ir::Instr*, std::vector<Relation>> byLeft_, byRight_;
  // What is being proved further up, to find the way around a loop.
  std::unordered_map<const ir::Instr*, int64_t> assumedLowest_, assumedHighest_;
  struct Goal {
    const ir::Instr* value;
    const ir::Instr* limit;
    int64_t offset;
  };
  std::vector<Goal> goals_;
  const ir::Instr* length_ = nullptr;  // the limit of the question that was asked
  int depth_ = 0;
  int steps_ = 0;
};

}  // namespace loonie::opt
