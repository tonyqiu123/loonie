#include "opt/vectors.h"

#include <algorithm>
#include <map>
#include <optional>
#include <set>
#include <unordered_map>
#include <utility>
#include <vector>

#include "opt/facts.h"
#include "opt/fast_loop.h"
#include "opt/memory.h"

namespace loonie::opt {
namespace {

using ir::Block;
using ir::Instr;
using ir::Op;
using ir::Ty;

// The fast loop calculates with two pairs at a time, so the next one can start while the
// processor still works on the first, and there are fewer jumps.
constexpr int kPairs = 2;
constexpr int64_t kRounds = 2 * kPairs;  // of the old loop, for one of the fast loop
constexpr size_t kLongest = 80;  // instructions in the loop

bool isFloatWork(const Instr& instr) {
  switch (instr.op) {
    case Op::FAdd:
    case Op::FSub:
    case Op::FMul:
    case Op::FDiv:
    case Op::FNeg:
    case Op::FSqrt: return instr.ty == Ty::F64;
    default: return false;
  }
}

bool isFloatLoad(const Instr& instr) { return instr.op == Op::ItemGet && instr.ty == Ty::F64; }
bool isFloatStore(const Instr& instr) {
  return instr.op == Op::ItemSet && instr.args[3]->ty == Ty::F64;
}

// A loop of one block, and what the fast version of it needs to know.
class Candidate {
 public:
  Candidate(const CountedLoop& loop, const MemoryKinds& kinds)
      : loop(loop), body_(loop.header), kinds_(kinds) {}

  bool fits(Facts& facts) {
    if (body_->instrs.size() > kLongest) return false;
    if (loop.end->block == body_ && !loop.end->isConst()) return false;
    for (Instr* instr : body_->instrs) {
      if (!classify(instr)) return false;
    }
    if (stores_.empty() || !findOverlaps()) return false;
    // All questions come before the first change.
    loop.learnLimits(facts);
    for (const Instr* instr : early) {
      if (instr->op != Op::CheckIndex || instr->args[0]->block == body_) continue;
      if (facts.lowest(instr->args[0], loop.entry()) >= 0) neverNegative.insert(instr->args[0]);
    }
    return true;
  }

  // The distance of an index from the loop counter.
  std::optional<int64_t> offsetOf(const Instr* instr) const {
    auto found = offsets_.find(instr);
    return found == offsets_.end() ? std::nullopt : std::optional(found->second);
  }

  CountedLoop loop;
  std::vector<Instr*> early;                  // gives the same in every round
  std::vector<Instr*> work;                   // what the fast loop does with pairs
  std::vector<IndexCheck> checks;             // of indexes that change
  std::set<const Instr*> neverNegative;       // indexes that `early` checks
  std::set<std::pair<Instr*, Instr*>> apart;  // arrays that must not be the same

 private:
  // Whether the fast version can deal with it.
  bool classify(Instr* instr) {
    if (instr == loop.counter) {
      offsets_[instr] = 0;
      return true;
    }
    if (instr->op == Op::Phi) return false;  // a value from the round before
    if (instr == body_->terminator() || instr == body_->terminator()->args[0]) return true;
    if (canRunEarly(*instr)) {
      isEarly_.insert(instr);
      early.push_back(instr);
      if (isFloatLoad(*instr)) loads_.push_back(instr);
      return true;
    }
    if (auto offset = offsetFromCounter(*instr, offsets_)) {
      offsets_[instr] = *offset;
      return true;
    }
    if (instr->op == Op::CheckIndex) {
      auto offset = offsetOf(instr->args[0]);
      if (!offset || !isSteady(instr->args[1])) return false;
      offsets_[instr] = *offset;
      checks.push_back({instr->args[1], *offset});
      return true;
    }
    if (isFloatLoad(*instr) || isFloatStore(*instr)) {
      if (!isSteady(instr->args[0]) || !isSteady(instr->args[1])) return false;
      if (!offsetOf(instr->args[2])) return false;
      if (instr->op == Op::ItemSet && !isFloatOfLoop(instr->args[3])) return false;
      (instr->op == Op::ItemSet ? stores_ : loads_).push_back(instr);
    } else if (isFloatWork(*instr)) {
      if (!std::ranges::all_of(instr->args, [&](auto* arg) { return isFloatOfLoop(arg); })) {
        return false;
      }
    } else if (instr->op != Op::IntToFloat || !offsetOf(instr->args[0])) {
      return false;
    }
    isWork_.insert(instr);
    work.push_back(instr);
    return true;
  }

  bool isSteady(const Instr* instr) const {
    return instr->block != body_ || isEarly_.contains(instr);
  }
  bool isFloatOfLoop(const Instr* instr) const {
    return isSteady(instr) || isWork_.contains(instr);
  }

  // Whether it can run once, in front of the fast loop, although the checks of the changing
  // indexes have not happened then. If a check has been removed, it may be because of those. So
  // an item is only read early if its own check is still there and runs early as well.
  bool canRunEarly(const Instr& instr) const {
    if (!std::ranges::all_of(instr.args, [&](const Instr* arg) { return isSteady(arg); })) {
      return false;
    }
    switch (instr.op) {
      case Op::Const:
      case Op::Add:
      case Op::Sub:
      case Op::Mul:
      case Op::CheckIndex: return true;
      case Op::ItemGet:
        if (instr.args[2]->op != Op::CheckIndex) return false;
        // What if the loop writes to the same item? See findOverlaps().
        if (isFloatLoad(instr)) return true;
        break;
      case Op::ArrayLen:
      case Op::ArrayData: break;
      default: return isFloatWork(instr);
    }
    int kind = kinds_.of(instr);
    return std::ranges::none_of(body_->instrs, [&](const Instr* other) {
      return kinds_.mayWrite(*other, kind);
    });
  }

  // Several rounds at once read before the first of them has written, and what runs early is
  // read before all of them. That is right for different arrays, and where both use the item
  // with the same distance from the counter.
  bool findOverlaps() {
    for (Instr* store : stores_) {
      for (const auto* others : {&loads_, &stores_}) {
        for (Instr* other : *others) {
          if (offsetOf(other->args[2]) == offsetOf(store->args[2])) continue;
          if (other->args[0] == store->args[0]) return false;
          apart.insert(std::minmax(store->args[0], other->args[0],
                                   [](auto* a, auto* b) { return a->id < b->id; }));
        }
      }
    }
    return true;
  }

  Block* body_;
  const MemoryKinds& kinds_;
  std::unordered_map<const Instr*, int64_t> offsets_;
  std::set<const Instr*> isEarly_, isWork_;
  std::vector<Instr*> loads_, stores_;
};

class Writer {
 public:
  Writer(ir::Function& function, const Candidate& old)
      : old_(old), fast_(function, old.loop) {}

  void run() {
    for (const Instr* instr : old_.early) runEarly(*instr);
    for (auto [a, b] : old_.apart) {
      const Instr& at = *old_.loop.counter;
      Instr* same = fast_.emit(fast_.front(), Op::Eq, Ty::Bool, {steady(a), steady(b)}, at);
      fast_.require(fast_.emit(fast_.front(), Op::Not, Ty::Bool, {same}, at));
    }
    std::vector<IndexCheck> checks = old_.checks;
    for (IndexCheck& check : checks) check.length = steady(check.length);
    fast_.begin(kRounds, checks);
    // No round needs what another one does, so the order of the pairs does not matter. This one
    // puts loads next to loads.
    for (const Instr* instr : old_.work) {
      for (int pair = 0; pair < kPairs; ++pair) join(*instr, pair);
    }
    fast_.end({});
  }

 private:
  // What gives the same in every round.
  Instr* steady(Instr* instr) const {
    auto found = steady_.find(instr);
    return found == steady_.end() ? instr : found->second;
  }

  void runEarly(const Instr& instr) {
    std::vector<Instr*> args;
    for (Instr* arg : instr.args) args.push_back(steady(arg));
    if (instr.op == Op::CheckIndex) {
      if (!old_.neverNegative.contains(instr.args[0])) {
        Instr* zero = fast_.number(0);
        fast_.require(fast_.emit(fast_.front(), Op::Le, Ty::Bool, {zero, args[0]}, instr));
      }
      fast_.require(fast_.emit(fast_.front(), Op::Lt, Ty::Bool, args, instr));
      steady_[&instr] = args[0];
      return;
    }
    Instr* copy = fast_.emit(fast_.front(), instr.op, instr.ty, std::move(args), instr);
    copy->imm = instr.imm;
    copy->type = instr.type;
    steady_[&instr] = copy;
  }

  // Does the work of `instr` for two rounds, those of this pair.
  void join(const Instr& instr, int pair) {
    if (instr.op == Op::IntToFloat) {
      int64_t offset = *old_.offsetOf(instr.args[0]) + 2 * pair;
      Instr* first = fast_.emit(fast_.body(), Op::IntToFloat, Ty::F64, {index(offset)}, instr);
      Instr* second =
          fast_.emit(fast_.body(), Op::IntToFloat, Ty::F64, {index(offset + 1)}, instr);
      pairs_[pair][&instr] =
          fast_.emit(fast_.body(), Op::Pair, Ty::F64x2, {first, second}, instr);
      return;
    }
    std::vector<Instr*> args;
    if (instr.op == Op::ItemGet || instr.op == Op::ItemSet) {
      args = {steady(instr.args[0]), steady(instr.args[1]),
              index(*old_.offsetOf(instr.args[2]) + 2 * pair)};
      if (instr.op == Op::ItemSet) args.push_back(joined(instr.args[3], pair));
    } else {
      for (Instr* arg : instr.args) args.push_back(joined(arg, pair));
    }
    Ty ty = instr.op == Op::ItemSet ? Ty::Void : Ty::F64x2;
    Instr* both = fast_.emit(fast_.body(), instr.op, ty, std::move(args), instr);
    both->type = instr.type;
    pairs_[pair][&instr] = both;
  }

  Instr* index(int64_t offset) {
    if (offset == 0) return fast_.counter();
    Instr*& found = indexes_[offset];
    if (!found) {
      Instr* by = fast_.number(offset);
      found = fast_.emit(fast_.body(), Op::Add, Ty::I64, {fast_.counter(), by},
                         *old_.loop.counter);
    }
    return found;
  }

  Instr* joined(Instr* value, int pair) {
    auto changing = pairs_[pair].find(value);
    if (changing != pairs_[pair].end()) return changing->second;
    Instr*& same = twice_[value];
    if (!same) {
      Instr* single = steady(value);
      same = fast_.emit(fast_.front(), Op::Pair, Ty::F64x2, {single, single}, *value);
    }
    return same;
  }

  const Candidate& old_;
  FastLoop fast_;
  std::unordered_map<const Instr*, Instr*> steady_;  // the copies of what runs early
  std::unordered_map<const Instr*, Instr*> twice_;   // the same value in both halves
  std::unordered_map<const Instr*, Instr*> pairs_[kPairs];  // by the value of the old loop
  std::map<int64_t, Instr*> indexes_;                // by offset
};

}  // namespace

void vectorizeLoops(ir::Function& function) {
  MemoryKinds kinds(function);
  Facts facts(function);
  std::vector<Candidate> loops;
  for (const auto& block : function.blocks) {
    auto loop = CountedLoop::find(block.get(), block.get());
    if (!loop) continue;
    Candidate candidate(*loop, kinds);
    if (candidate.fits(facts)) loops.push_back(std::move(candidate));
  }
  for (const Candidate& loop : loops) Writer(function, loop).run();
  function.removeUnreachable();
}

}  // namespace loonie::opt
