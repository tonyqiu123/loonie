#include "opt/vectors.h"

#include <algorithm>
#include <map>
#include <optional>
#include <set>
#include <unordered_map>
#include <utility>
#include <vector>

#include "opt/facts.h"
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
constexpr int64_t kFarthest = 1 << 20;   // from the loop counter to an index. No sum overflows
constexpr size_t kLongest = 80;          // instructions in the loop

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

// A loop of one block that counts up by one, and what the fast version of it needs to know.
class Candidate {
 public:
  Candidate(Block* body, const MemoryKinds& kinds) : body(body), kinds_(kinds) {}

  bool fits(Facts& facts) {
    if (body->instrs.size() > kLongest || !findCounter()) return false;
    for (Instr* instr : body->instrs) {
      if (!classify(instr)) return false;
    }
    if (stores_.empty() || !findOverlaps()) return false;
    learnLimits(facts);
    return true;
  }

  // The distance of an index from the loop counter.
  std::optional<int64_t> offsetOf(const Instr* instr) const {
    auto found = offsets_.find(instr);
    return found == offsets_.end() ? std::nullopt : std::optional(found->second);
  }

  struct Check {
    Instr* length;
    int64_t offset;
  };

  Block* body;
  Block* outside = nullptr;  // where the loop is entered from
  Instr* counter = nullptr;
  Instr* start = nullptr;                     // the first value of the counter
  Instr* end = nullptr;                       // after the first round, the counter is below this
  int64_t lowestStart = 0, lowestEnd = 0;     // as far as is known
  std::vector<Instr*> early;                  // gives the same in every round
  std::vector<Instr*> work;                   // what the fast loop does with pairs
  std::vector<Check> checks;                  // of indexes that change
  std::set<const Instr*> neverNegative;       // indexes that `early` checks
  std::set<std::pair<Instr*, Instr*>> apart;  // arrays that must not be the same

 private:
  bool findCounter() {
    if (body->preds.size() != 2 || body->succs.size() != 2 || body->succs[0] != body) return false;
    size_t back = body->preds[0] == body ? 0 : 1;
    outside = body->preds[1 - back];
    const Instr* test = body->terminator()->args[0];
    if (outside == body || body->succs[1] == body || test->op != Op::Lt) return false;
    const Instr* next = test->args[0];
    end = test->args[1];
    if (end->block == body || next->op != Op::Add || next->block != body) return false;
    counter = next->args[0];
    const Instr* step = next->args[1];
    if (counter->op != Op::Phi || counter->block != body || counter->args[back] != next) {
      return false;
    }
    start = counter->args[1 - back];
    return step->isConst() && step->imm == 1;
  }

  // Whether the fast version can deal with it.
  bool classify(Instr* instr) {
    if (instr == counter) {
      offsets_[instr] = 0;
      return true;
    }
    if (instr->op == Op::Phi) return false;  // a value from the round before
    if (instr == body->terminator() || instr == body->terminator()->args[0]) return true;
    if (canRunEarly(*instr)) {
      isEarly_.insert(instr);
      early.push_back(instr);
      if (isFloatLoad(*instr)) loads_.push_back(instr);
      return true;
    }
    if (instr->op == Op::Add && instr->args[1]->isConst()) {
      auto offset = offsetOf(instr->args[0]);
      if (!offset || std::abs(instr->args[1]->imm) > kFarthest) return false;
      offsets_[instr] = *offset + instr->args[1]->imm;
      return std::abs(offsets_[instr]) <= kFarthest;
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
    return instr->block != body || isEarly_.contains(instr);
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
    return std::ranges::none_of(body->instrs, [&](const Instr* other) {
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

  // Asks before the first change, because the facts refer to the old code. Only what is known
  // on the way into the loop counts: its own checks have not happened yet in the fast version.
  void learnLimits(Facts& facts) {
    Facts::Point entry = facts.before(outside->terminator());
    entry.next = body;
    lowestStart = facts.lowest(start, entry);
    lowestEnd = facts.lowest(end, entry);
    for (const Instr* instr : early) {
      if (instr->op != Op::CheckIndex || instr->args[0]->block == body) continue;
      if (facts.lowest(instr->args[0], entry) >= 0) neverNegative.insert(instr->args[0]);
    }
  }

  const MemoryKinds& kinds_;
  std::unordered_map<const Instr*, int64_t> offsets_;
  std::set<const Instr*> isEarly_, isWork_;
  std::vector<Instr*> loads_, stores_;
};

// Writes the fast loop:
//
//   outside -> conditions -> fast loop -> joined -> old loop
//                    \______________________/
class Writer {
 public:
  Writer(ir::Function& function, const Candidate& loop) : function_(function), loop_(loop) {}

  void run() {
    here_ = function_.addBlock();
    redirect(loop_.outside, loop_.body, here_, [](const Instr*) { return nullptr; });
    joined_ = function_.addBlock();
    first_ = emit(joined_, Op::Phi, Ty::I64, {}, *loop_.counter);

    for (Instr* instr : loop_.early) runEarly(*instr);
    Instr* last = findLast();
    for (auto [a, b] : loop_.apart) {
      const Instr& at = *loop_.counter;
      Instr* same = emit(here_, Op::Eq, Ty::Bool, {steady(a), steady(b)}, at);
      require(emit(here_, Op::Not, Ty::Bool, {same}, at));
    }
    require(emit(here_, Op::Le, Ty::Bool, {loop_.start, last}, *loop_.counter));
    writeLoop(last);

    emit(joined_, Op::Jump, Ty::Void, {}, *loop_.counter);
    connect(joined_, loop_.body);
    loop_.counter->args.push_back(first_);
  }

 private:
  // `like` gives the place in the source.
  Instr* emit(Block* block, Op op, Ty ty, std::vector<Instr*> args, const Instr& like) {
    Instr* instr = function_.append(block, op, ty, std::move(args), 0, like.loc);
    instr->inlinedAt = like.inlinedAt;
    return instr;
  }
  Instr* number(int64_t value) {
    return function_.append(here_, Op::Const, Ty::I64, {}, value);
  }

  // Without it, everything is left to the old loop.
  void require(Instr* condition) {
    emit(here_, Op::Branch, Ty::Void, {condition}, *condition);
    Block* next = function_.addBlock();
    connect(here_, next);
    connect(here_, joined_);
    first_->args.push_back(loop_.start);
    here_ = next;
  }

  // What gives the same in every round.
  Instr* steady(Instr* instr) const {
    auto found = steady_.find(instr);
    return found == steady_.end() ? instr : found->second;
  }

  void runEarly(const Instr& instr) {
    std::vector<Instr*> args;
    for (Instr* arg : instr.args) args.push_back(steady(arg));
    if (instr.op == Op::CheckIndex) {
      if (!loop_.neverNegative.contains(instr.args[0])) {
        require(emit(here_, Op::Le, Ty::Bool, {number(0), args[0]}, instr));
      }
      require(emit(here_, Op::Lt, Ty::Bool, args, instr));
      steady_[&instr] = args[0];
      return;
    }
    Instr* copy = emit(here_, instr.op, instr.ty, std::move(args), instr);
    copy->imm = instr.imm;
    copy->type = instr.type;
    steady_[&instr] = copy;
  }

  // The last value of the counter with which the fast loop can do its rounds.
  Instr* findLast() {
    int64_t lowest = 0;
    std::map<Instr*, int64_t, decltype([](auto* a, auto* b) { return a->id < b->id; })> farthest;
    for (auto [length, offset] : loop_.checks) {
      lowest = std::max(lowest, -offset);
      auto [entry, isNew] = farthest.try_emplace(steady(length), offset);
      if (!isNew) entry->second = std::max(entry->second, offset);
    }
    if (loop_.lowestStart < lowest) {
      require(emit(here_, Op::Le, Ty::Bool, {number(lowest), loop_.start}, *loop_.counter));
    }
    // A loop with its test at the end can start with a counter that is not below the end. With
    // this, no difference below can overflow, because the start is not negative.
    if (loop_.lowestEnd < 0) {
      require(emit(here_, Op::Lt, Ty::Bool, {loop_.start, loop_.end}, *loop_.counter));
    }
    auto minus = [&](Instr* value, int64_t by) {
      return emit(here_, Op::Add, Ty::I64, {value, number(-by)}, *loop_.counter);
    };
    Instr* last = minus(loop_.end, kRounds + 1);  // one round is for the old loop
    for (auto [length, offset] : farthest) {
      Instr* other = minus(length, kRounds + offset);
      Instr* isLess = emit(here_, Op::Lt, Ty::Bool, {other, last}, *loop_.counter);
      last = emit(here_, Op::Select, Ty::I64, {isLess, other, last}, *loop_.counter);
    }
    return last;
  }

  void writeLoop(Instr* last) {
    Block* before = here_;
    fast_ = function_.addBlock();
    Instr* counter = emit(fast_, Op::Phi, Ty::I64, {loop_.start}, *loop_.counter);
    indexes_[0] = counter;
    Instr* step = number(kRounds);
    // No round needs what another one does, so the order of the pairs does not matter. This one
    // puts loads next to loads.
    for (const Instr* instr : loop_.work) {
      for (int pair = 0; pair < kPairs; ++pair) join(*instr, pair);
    }
    emit(before, Op::Jump, Ty::Void, {}, *loop_.counter);
    connect(before, fast_);

    Instr* next = emit(fast_, Op::Add, Ty::I64, {counter, step}, *loop_.counter);
    Instr* goesOn = emit(fast_, Op::Le, Ty::Bool, {next, last}, *loop_.counter);
    emit(fast_, Op::Branch, Ty::Void, {goesOn}, *loop_.counter);
    connect(fast_, fast_);
    counter->args.push_back(next);
    connect(fast_, joined_);
    first_->args.push_back(next);
  }

  // Does the work of `instr` for two rounds, those of this pair.
  void join(const Instr& instr, int pair) {
    if (instr.op == Op::IntToFloat) {
      int64_t offset = *loop_.offsetOf(instr.args[0]) + 2 * pair;
      Instr* first = emit(fast_, Op::IntToFloat, Ty::F64, {index(offset)}, instr);
      Instr* second = emit(fast_, Op::IntToFloat, Ty::F64, {index(offset + 1)}, instr);
      pairs_[pair][&instr] = emit(fast_, Op::Pair, Ty::F64x2, {first, second}, instr);
      return;
    }
    std::vector<Instr*> args;
    if (instr.op == Op::ItemGet || instr.op == Op::ItemSet) {
      args = {steady(instr.args[0]), steady(instr.args[1]),
              index(*loop_.offsetOf(instr.args[2]) + 2 * pair)};
      if (instr.op == Op::ItemSet) args.push_back(joined(instr.args[3], pair));
    } else {
      for (Instr* arg : instr.args) args.push_back(joined(arg, pair));
    }
    Ty ty = instr.op == Op::ItemSet ? Ty::Void : Ty::F64x2;
    Instr* both = emit(fast_, instr.op, ty, std::move(args), instr);
    both->type = instr.type;
    pairs_[pair][&instr] = both;
  }

  Instr* index(int64_t offset) {
    Instr*& found = indexes_[offset];
    if (!found) {
      Instr* by = number(offset);
      found = emit(fast_, Op::Add, Ty::I64, {indexes_.at(0), by}, *loop_.counter);
    }
    return found;
  }

  Instr* joined(Instr* value, int pair) {
    auto changing = pairs_[pair].find(value);
    if (changing != pairs_[pair].end()) return changing->second;
    Instr*& same = twice_[value];
    if (!same) {
      Instr* single = steady(value);
      same = emit(here_, Op::Pair, Ty::F64x2, {single, single}, *value);
    }
    return same;
  }

  ir::Function& function_;
  const Candidate& loop_;
  Instr* first_ = nullptr;   // the value of the counter that the old loop starts with now
  Block* here_ = nullptr;    // the end of the conditions
  Block* joined_ = nullptr;
  Block* fast_ = nullptr;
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
    Candidate loop(block.get(), kinds);
    if (loop.fits(facts)) loops.push_back(std::move(loop));
  }
  for (const Candidate& loop : loops) Writer(function, loop).run();
  function.removeUnreachable();
}

}  // namespace loonie::opt
