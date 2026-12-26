// Which loops vectors.cpp can do several rounds of at once, and what it needs to know about them.
#pragma once

#include <cstdint>
#include <optional>
#include <set>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "ir/ir.h"
#include "opt/facts.h"
#include "opt/fast_loop.h"
#include "opt/memory.h"
#include "opt/nulls.h"

namespace loonie::opt {

// A select, a phi behind two ways that meet again, or what a store writes that only some rounds do.
struct Pick {
  ir::Instr* condition;
  ir::Instr* yes;
  ir::Instr* no;
};

// A value that goes from one round to the next.
struct Total {
  ir::Instr* phi;
  ir::Instr* last;  // its value at the end of a round
  // An int that each round adds something to, or the best of all numbers so far. Floats are not
  // added up in another order, because each addition rounds.
  enum Kind { Sum, Largest, Smallest } kind = Sum;
  std::vector<ir::Instr*> items = {};  // of the best: what a round compares with it, in order
  bool takesEqualOnes = false;         // so the best zero is the last one, and not the first
};

// The comparison of pairs that does the same as one of numbers, if `instr` is one.
std::optional<ir::Op> comparisonOfPairs(const ir::Instr& instr);

// A loop without other loops in it, and what the fast version of it needs to know.
class Candidate {
 public:
  Candidate(const CountedLoop& loop, const MemoryKinds& kinds, const Nulls& nulls,
            bool comparesInts)
      : loop(loop), kinds_(kinds), nulls_(nulls), comparesInts_(comparesInts) {}

  bool fits(Facts& facts);

  // The distance of an index from the loop counter.
  std::optional<int64_t> offsetOf(const ir::Instr* instr) const;

  // Whether it is a sum that starts with this phi.
  bool belongsTo(const ir::Instr* value, const ir::Instr* phi) const;

  // If it is one. For the store of `if x < a[i] { a[i] = x; }`, that is x or the old item: a round
  // that does not store can as well write what is there already.
  std::optional<Pick> pickOf(const ir::Instr* instr) const;

  // About how many pairs there are at once if the fast loop does each step for all groups of
  // rounds before the next step. Not for one that needs singles.
  int pairsAtOnce(int groups) const;

  CountedLoop loop;
  std::vector<ir::Instr*> early;               // gives the same in every round
  std::vector<ir::Instr*> work;                // what the fast loop does with the items
  std::vector<Total> totals;
  // Pairs cannot multiply ints, and on x86-64 not compare them either. Then the fast loop does its
  // rounds with single numbers. That is still faster if there are totals, because each round has
  // its own one to wait for, or if only some rounds store, because the loop has indexes to check
  // and jumps a lot. Here, `work` includes what the loop does with the totals.
  bool needsSingles = false;
  std::vector<IndexCheck> checks;              // of indexes that change
  std::set<const ir::Instr*> neverNegative;    // indexes that `early` checks
  std::set<std::pair<ir::Instr*, ir::Instr*>> apart;  // arrays that must not be the same

 private:
  // Puts all instructions of the loop into one line, as if no round could skip any of them. That
  // needs a loop whose branches meet again at once.
  bool lineUp();
  void addBlock(ir::Block* block);

  bool isInside(const ir::Instr* instr) const { return inside_.contains(instr->block); }

  // Whether the fast version can deal with it.
  bool classify(ir::Instr* instr);
  std::vector<ir::Instr*> operandsOf(const ir::Instr* instr) const;
  // Turns a store that only some rounds do into one for all of them, see pickOf(). That needs a
  // round to have read the item before, because the index may be out of range otherwise.
  bool storeAlways(const ir::Instr* store);
  // Those that are in pairs. Indexes and the addresses of items are not.
  std::vector<ir::Instr*> pairsFor(const ir::Instr* instr) const;

  bool isSteady(const ir::Instr* instr) const {
    return !isInside(instr) || isEarly_.contains(instr);
  }
  bool isPairOrSteady(const ir::Instr* instr) const;

  // Finds out what the loop does with a value from the round before. All instructions on the way
  // from there to the end of the round get an owner.
  bool understand(Total& total);
  // Whether `value` is the phi plus something that has nothing to do with it.
  bool isSum(ir::Instr* value, ir::Instr* phi);
  // Whether `value` is the better one of the phi and some numbers.
  bool isBest(ir::Instr* value, Total& total);

  // Whether it can run once, in front of the fast loop, although the checks of the changing
  // indexes have not happened then. If a check has been removed, it may be because of those. So
  // an item is only read early if its own check is still there and runs early as well. And an
  // array is only read early if there certainly is one.
  bool canRunEarly(const ir::Instr& instr) const;

  // Several rounds at once read before the first of them has written, and what runs early is
  // read before all of them. That is right for different arrays, and where both use the item
  // with the same distance from the counter.
  bool findOverlaps();

  const MemoryKinds& kinds_;
  const Nulls& nulls_;
  bool comparesInts_;
  std::unordered_set<const ir::Block*> inside_;
  std::unordered_set<const ir::Block*> skipped_;      // by some of the rounds
  std::vector<ir::Instr*> instrs_;                    // of the whole loop, without jumps
  std::unordered_map<const ir::Instr*, Pick> picks_;  // for the phis between the blocks
  std::unordered_map<const ir::Instr*, int64_t> offsets_;
  std::unordered_set<const ir::Instr*> isEarly_, isWork_;
  std::unordered_set<const ir::Instr*> carried_;      // depends on the round before
  std::unordered_map<const ir::Instr*, ir::Instr*> owner_;  // of those, the phi that they change
  std::vector<ir::Instr*> loads_, stores_;
};

}  // namespace loonie::opt
