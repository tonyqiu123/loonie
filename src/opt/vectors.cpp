#include "opt/vectors.h"

#include <map>
#include <optional>
#include <unordered_map>
#include <utility>
#include <vector>

#include "opt/candidate.h"

namespace loonie::opt {
namespace {

using ir::Block;
using ir::Instr;
using ir::Op;
using ir::Ty;

// The fast loop calculates with several pairs at a time, so the next one can start while the
// processor still works on the first, and there are fewer jumps. What goes from one round to the
// next has to wait for the round before, so a loop with such values gets more pairs. With many
// values, there are not enough registers for that.
constexpr int kPairs = 2;
constexpr int kPairsForTotals = 4;
constexpr size_t kMostWideTotals = 2;

// A bool becomes a mask: a pair of ints that are -1 for yes, or 0.
Ty pairOf(Ty ty) { return ty == Ty::F64 ? Ty::F64x2 : Ty::I64x2; }

class Writer {
 public:
  Writer(ir::Function& function, const Candidate& old)
      : old_(old), fast_(function, old.loop, phisOf(old.totals)) {
    bool isWide = !old.totals.empty() && old.totals.size() <= kMostWideTotals;
    pairs_.resize(isWide ? kPairsForTotals : kPairs);
    for (size_t i = 0; i < pairs_.size(); ++i) pairs_[i].offset = 2 * static_cast<int64_t>(i);
  }

  void run() {
    for (const Instr* instr : old_.early) runEarly(*instr);
    for (auto [a, b] : old_.apart) {
      const Instr& at = *old_.loop.counter;
      Instr* same = fast_.emit(fast_.front(), Op::Eq, Ty::Bool, {steady(a), steady(b)}, at);
      fast_.require(fast_.emit(fast_.front(), Op::Not, Ty::Bool, {same}, at));
    }
    std::vector<IndexCheck> checks = old_.checks;
    for (IndexCheck& check : checks) check.length = steady(check.length);
    fast_.begin(2 * std::ssize(pairs_), checks);
    for (size_t i = 0; i < old_.totals.size(); ++i) {
      Instr* start = old_.totals[i].kind == Total::Sum ? same(0) : twice(fast_.start(i));
      for (Pair& pair : pairs_) pair.totals.push_back(fast_.carry(start));
    }
    // No round needs what another one does, so the order of the pairs does not matter. This one
    // puts loads next to loads.
    for (const Instr* instr : old_.work) {
      for (Pair& pair : pairs_) join(*instr, pair);
    }
    std::vector<Instr*> results;
    for (size_t i = 0; i < old_.totals.size(); ++i) {
      bool isSum = old_.totals[i].kind == Total::Sum;
      results.push_back(isSum ? finishSum(i) : finishBest(i));
    }
    fast_.end(results, again_);
  }

 private:
  // Two neighbouring rounds.
  struct Pair {
    int64_t offset = 0;
    std::vector<Instr*> totals;                         // when the rounds begin
    std::unordered_map<const Instr*, Instr*> values;    // by the value of the old loop
  };
  // What a round adds to a sum. Null if that is nothing.
  struct Gain {
    Instr* value = nullptr;
    bool isNegative = false;
    bool isOne = false;
  };

  static std::vector<Instr*> phisOf(const std::vector<Total>& totals) {
    std::vector<Instr*> phis;
    for (const Total& total : totals) phis.push_back(total.phi);
    return phis;
  }

  // --- In front of the loop ---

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

  // The same int in both halves.
  Instr* same(int64_t value) {
    Instr*& found = same_[value];
    if (!found) {
      Instr* single = fast_.number(value);
      found = fast_.emit(fast_.front(), Op::Pair, Ty::I64x2, {single, single}, *old_.loop.counter);
    }
    return found;
  }

  Instr* twice(Instr* value) {
    if (value->ty == Ty::Bool && value->isConst()) return same(value->imm ? -1 : 0);
    Instr*& found = twice_[value];
    if (found) return found;
    Instr* single = steady(value);
    if (value->ty == Ty::Bool) {
      Instr *yes = fast_.number(-1), *no = fast_.number(0);
      single = fast_.emit(fast_.front(), Op::Select, Ty::I64, {single, yes, no}, *value);
    }
    return found = fast_.emit(fast_.front(), Op::Pair, pairOf(value->ty), {single, single}, *value);
  }

  // --- The rounds ---

  Instr* emit(Op op, Ty ty, std::vector<Instr*> args, const Instr& like) {
    return fast_.emit(fast_.body(), op, ty, std::move(args), like);
  }

  // Does the work of `instr` for two rounds.
  void join(const Instr& instr, Pair& pair) {
    pair.values[&instr] = joinedWork(instr, pair);
  }

  Instr* joinedWork(const Instr& instr, const Pair& pair) {
    if (auto pick = old_.pickOf(&instr)) {
      Instr* mask = joined(pick->condition, pair);
      Instr *yes = joined(pick->yes, pair), *no = joined(pick->no, pair);
      return emit(Op::PairSelect, pairOf(instr.ty), {mask, yes, no}, instr);
    }
    if (instr.op == Op::IntToFloat) {
      int64_t offset = *old_.offsetOf(instr.args[0]) + pair.offset;
      Instr* first = emit(Op::IntToFloat, Ty::F64, {index(offset)}, instr);
      Instr* second = emit(Op::IntToFloat, Ty::F64, {index(offset + 1)}, instr);
      return emit(Op::Pair, Ty::F64x2, {first, second}, instr);
    }
    std::vector<Instr*> args;
    if (instr.op == Op::ItemGet || instr.op == Op::ItemSet) {
      Instr* at = index(*old_.offsetOf(instr.args[2]) + pair.offset);
      args = {steady(instr.args[0]), steady(instr.args[1]), at};
      if (instr.op == Op::ItemSet) args.push_back(joined(instr.args[3], pair));
    } else {
      for (Instr* arg : instr.args) args.push_back(joined(arg, pair));
    }
    if (auto comparison = comparisonOfPairs(instr)) {
      return emit(*comparison, Ty::I64x2, std::move(args), instr);
    }
    if (instr.op == Op::Not) return emit(Op::Xor, Ty::I64x2, {args[0], same(-1)}, instr);
    Ty ty = instr.op == Op::ItemSet ? Ty::Void : pairOf(instr.ty);
    Instr* both = emit(instr.op, ty, std::move(args), instr);
    both->type = instr.type;
    return both;
  }

  Instr* index(int64_t offset) {
    if (offset == 0) return fast_.counter();
    Instr*& found = indexes_[offset];
    if (!found) {
      Instr* by = fast_.number(offset);
      found = emit(Op::Add, Ty::I64, {fast_.counter(), by}, *old_.loop.counter);
    }
    return found;
  }

  Instr* joined(Instr* value, const Pair& pair) {
    auto changing = pair.values.find(value);
    return changing != pair.values.end() ? changing->second : twice(value);
  }

  // --- Sums ---

  using Gains = std::unordered_map<const Instr*, Gain>;

  // What has been added between the phi and `value`.
  Gain gainOf(const Instr* value, const Instr* phi, const Pair& pair, Gains& known) {
    if (value == phi) return {};
    if (auto found = known.find(value); found != known.end()) return found->second;
    Gain gain;
    if (auto pick = old_.pickOf(value)) {
      Gain yes = gainOf(pick->yes, phi, pair, known), no = gainOf(pick->no, phi, pair, known);
      gain = choose(joined(pick->condition, pair), yes, no, *value);
    } else {
      bool isFirst = old_.belongsTo(value->args[0], phi);
      Instr* item = value->args[isFirst ? 1 : 0];
      Gain more{joined(item, pair), value->op == Op::Sub, item->isConst() && item->imm == 1};
      gain = plus(gainOf(value->args[isFirst ? 0 : 1], phi, pair, known), more, *value);
    }
    return known[value] = gain;
  }

  Gain plus(Gain a, Gain b, const Instr& like) {
    if (!a.value || !b.value) return a.value ? a : b;
    if (a.isNegative == b.isNegative) {
      return {emit(Op::Add, Ty::I64x2, {a.value, b.value}, like), a.isNegative};
    }
    if (a.isNegative) std::swap(a, b);
    return {emit(Op::Sub, Ty::I64x2, {a.value, b.value}, like)};
  }

  Gain choose(Instr* mask, Gain yes, Gain no, const Instr& like) {
    if (!yes.value && !no.value) return {};
    if (yes.value && no.value) {
      if (yes.isNegative != no.isNegative) {
        no = {emit(Op::Sub, Ty::I64x2, {same(0), no.value}, like), yes.isNegative};
      }
      Instr* chosen = emit(Op::PairSelect, Ty::I64x2, {mask, yes.value, no.value}, like);
      return {chosen, yes.isNegative};
    }
    if (no.value) mask = emit(Op::Xor, Ty::I64x2, {mask, same(-1)}, like);
    const Gain& gain = yes.value ? yes : no;
    if (gain.isOne) return {mask, !gain.isNegative};  // the mask is -1 where one is added
    return {emit(Op::And, Ty::I64x2, {gain.value, mask}, like), gain.isNegative};
  }

  // Each pair adds up its own rounds. After the loop, all of that comes together.
  Instr* finishSum(size_t i) {
    const Total& total = old_.totals[i];
    Instr* all = nullptr;
    for (Pair& pair : pairs_) {
      Gains known;
      Gain gain = gainOf(total.last, total.phi, pair, known);
      Instr* next = pair.totals[i];
      if (gain.value) {
        Op op = gain.isNegative ? Op::Sub : Op::Add;
        next = emit(op, Ty::I64x2, {next, gain.value}, *total.phi);
      }
      FastLoop::setNext(pair.totals[i], next);
      all = all ? after(Op::Add, Ty::I64x2, {all, next}, total) : next;
    }
    return after(Op::Add, Ty::I64, {fast_.start(i), after(Op::AddHalves, Ty::I64, {all}, total)},
                 total);
  }

  // --- The best number ---

  Instr* finishBest(size_t i) {
    const Total& total = old_.totals[i];
    Op best = total.kind == Total::Largest ? Op::PairMax : Op::PairMin;
    Ty ty = total.phi->ty;
    Instr* all = nullptr;
    for (Pair& pair : pairs_) {
      Instr* next = pair.totals[i];
      for (Instr* item : total.items) {
        next = emit(best, pairOf(ty), {joined(item, pair), next}, *total.phi);
      }
      FastLoop::setNext(pair.totals[i], next);
      all = all ? after(best, pairOf(ty), {next, all}, total) : next;
    }
    Instr* first = after(Op::Half, ty, {all}, total);
    Instr* second = after(Op::Half, ty, {all}, total);
    second->imm = 1;
    std::vector<Instr*> compared = {first, second};
    if (total.kind == Total::Smallest) std::swap(compared[0], compared[1]);
    Instr* takesSecond = after(ty == Ty::F64 ? Op::FLt : Op::Lt, Ty::Bool, compared, total);
    Instr* result = after(Op::Select, ty, {takesSecond, second, first}, total);
    if (ty == Ty::F64) {
      Instr* isUnclear = isUnclearZero(i, result);
      Instr* yes = fast_.constant(Ty::Bool, 1);
      again_ = again_ ? after(Op::Select, Ty::Bool, {again_, yes, isUnclear}, total) : isUnclear;
    }
    return result;
  }

  // 0.0 and -0.0 are equal. If one of them is the best number, the order of the rounds decides
  // which one it is, and only the old loop has that. That is fine because a loop that looks for the
  // best float writes nothing. But the first value stays if nothing is better.
  Instr* isUnclearZero(size_t i, Instr* result) {
    const Total& total = old_.totals[i];
    Instr* zero = fast_.constant(Ty::F64, 0);
    Instr* isZero = after(Op::FEq, Ty::Bool, {result, zero}, total);
    if (total.takesEqualOnes) return isZero;
    Instr* startIsZero = after(Op::FEq, Ty::Bool, {fast_.start(i), zero}, total);
    Instr* no = fast_.constant(Ty::Bool, 0);
    return after(Op::Select, Ty::Bool, {startIsZero, no, isZero}, total);
  }

  // Behind the fast loop.
  Instr* after(Op op, Ty ty, std::vector<Instr*> args, const Total& total) {
    return fast_.emit(fast_.exit(), op, ty, std::move(args), *total.phi);
  }

  const Candidate& old_;
  FastLoop fast_;
  std::vector<Pair> pairs_;
  std::unordered_map<const Instr*, Instr*> steady_;  // the copies of what runs early
  std::unordered_map<const Instr*, Instr*> twice_;   // the same value in both halves
  std::map<int64_t, Instr*> same_;                   // the same for constants
  std::map<int64_t, Instr*> indexes_;                // by offset
  Instr* again_ = nullptr;                           // whether the old loop has to do it all
};

std::optional<CountedLoop> findLoop(Block* header) {
  for (Block* last : header->preds) {
    if (auto loop = CountedLoop::find(header, last)) return loop;
  }
  return std::nullopt;
}

}  // namespace

void vectorizeLoops(ir::Function& function, bool comparesPairsOfInts) {
  MemoryKinds kinds(function);
  Facts facts(function);
  std::vector<Candidate> loops;
  for (const auto& block : function.blocks) {
    auto loop = findLoop(block.get());
    if (!loop) continue;
    Candidate candidate(*loop, kinds, comparesPairsOfInts);
    if (candidate.fits(facts)) loops.push_back(std::move(candidate));
  }
  for (const Candidate& loop : loops) Writer(function, loop).run();
  function.removeUnreachable();
}

}  // namespace loonie::opt
