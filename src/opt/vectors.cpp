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
// next has to wait for the round before, so a loop with such values gets more groups of rounds.
// With many values, there are not enough registers for that.
constexpr int kGroups = 2;
constexpr int kGroupsForTotals = 4;
constexpr size_t kMostWideTotals = 2;
// With single numbers, it takes so many rounds until less waiting makes up for putting the totals
// together (measured on a Neoverse N2).
constexpr int64_t kLeastForSingles = 12;

// Single numbers need more groups as well, for as few jumps back as with pairs.
int countGroups(const Candidate& old) {
  if (old.totals.size() > kMostWideTotals) return kGroups;
  return old.totals.empty() && !old.needsSingles ? kGroups : kGroupsForTotals;
}

class Writer {
 public:
  Writer(ir::Function& function, const Candidate& old, int pairRegisters)
      : old_(old),
        width_(old.needsSingles ? 1 : 2),
        groups_(countGroups(old)),
        isGroupByGroup_(old.needsSingles || old.pairsAtOnce(std::ssize(groups_)) > pairRegisters),
        fast_(function, old.loop, width_ * std::ssize(groups_), phisOf(old.totals),
              old.needsSingles ? kLeastForSingles : 0) {
    for (int i = 0; i < std::ssize(groups_); ++i) groups_[i].offset = width_ * i;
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
    fast_.begin(checks);
    for (size_t i = 0; i < old_.totals.size(); ++i) {
      Instr* start = old_.totals[i].kind == Total::Sum ? same(0) : spread(fast_.start(i));
      for (Group& group : groups_) {
        group.totals.push_back(fast_.carry(start));
        group.values[old_.totals[i].phi] = group.totals.back();
      }
    }
    doRounds();
    std::vector<Instr*> results;
    for (size_t i = 0; i < old_.totals.size(); ++i) {
      bool isSum = old_.totals[i].kind == Total::Sum;
      results.push_back(isSum ? finishSum(i) : finishBest(i));
    }
    fast_.end(results, again_);
  }

 private:
  // The rounds whose values share registers: two neighbours, or one alone.
  struct Group {
    int64_t offset = 0;
    std::vector<Instr*> totals, nextTotals;             // when the rounds begin, and at their end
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

  // For the values of a group. A bool becomes a mask: a pair of ints that are -1 for yes, or 0.
  Ty typeOf(Ty ty) const {
    if (width_ == 1) return ty;
    return ty == Ty::F64 ? Ty::F64x2 : Ty::I64x2;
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

  // The same int for all rounds of a group.
  Instr* same(int64_t value) {
    Instr*& found = same_[value];
    if (found) return found;
    found = fast_.number(value);
    if (width_ == 1) return found;
    return found = fast_.emit(fast_.front(), Op::Pair, Ty::I64x2, {found, found},
                              *old_.loop.counter);
  }

  Instr* spread(Instr* value) {
    if (width_ == 1) return steady(value);
    if (value->ty == Ty::Bool && value->isConst()) return same(value->imm ? -1 : 0);
    Instr*& found = spread_[value];
    if (found) return found;
    Instr* single = steady(value);
    if (value->ty == Ty::Bool) {
      Instr *yes = fast_.number(-1), *no = fast_.number(0);
      single = fast_.emit(fast_.front(), Op::Select, Ty::I64, {single, yes, no}, *value);
    }
    return found = fast_.emit(fast_.front(), Op::Pair, typeOf(value->ty), {single, single}, *value);
  }

  // --- The rounds ---

  Instr* emit(Op op, Ty ty, std::vector<Instr*> args, const Instr& like) {
    return fast_.emit(fast_.body(), op, ty, std::move(args), like);
  }

  // No round needs what another one does, so any order is right. One group after the other needs
  // the fewest registers. But `y[i] = y[i] + a * x[i]` takes 13 to 16% longer that way on a Xeon
  // 8370C, and one instruction of arm64 can do two loads that are next to each other.
  void doRounds() {
    if (!isGroupByGroup_) {
      for (const Instr* instr : old_.work) {
        for (Group& group : groups_) group.values[instr] = joinedWork(*instr, group);
      }
    }
    for (Group& group : groups_) {
      if (isGroupByGroup_) {
        for (const Instr* instr : old_.work) group.values[instr] = joinedWork(*instr, group);
      }
      for (size_t i = 0; i < old_.totals.size(); ++i) {
        bool isSum = old_.totals[i].kind == Total::Sum;
        group.nextTotals.push_back(isSum ? nextSum(i, group) : nextBest(i, group));
        FastLoop::setNext(group.totals[i], group.nextTotals.back());
      }
    }
  }

  // Does the work of `instr` for the rounds of a group.
  Instr* joinedWork(const Instr& instr, const Group& group) {
    auto pick = old_.pickOf(&instr);
    if (pick && instr.op != Op::ItemSet) return picked(*pick, group, instr);
    if (instr.op == Op::IntToFloat) {
      int64_t offset = *old_.offsetOf(instr.args[0]) + group.offset;
      Instr* first = emit(Op::IntToFloat, Ty::F64, {index(offset)}, instr);
      if (width_ == 1) return first;
      Instr* second = emit(Op::IntToFloat, Ty::F64, {index(offset + 1)}, instr);
      return emit(Op::Pair, Ty::F64x2, {first, second}, instr);
    }
    std::vector<Instr*> args;
    if (instr.op == Op::ItemGet || instr.op == Op::ItemSet) {
      Instr* at = index(*old_.offsetOf(instr.args[2]) + group.offset);
      args = {steady(instr.args[0]), steady(instr.args[1]), at};
      // Storing in every round would take longer here if the condition is nearly always the same.
      if (pick && width_ == 1) {
        args.push_back(joined(instr.args[3], group));
        fast_.storeIf(joined(pick->condition, group), pick->yes == instr.args[3], args, instr);
        return nullptr;
      }
      if (instr.op == Op::ItemSet) {
        args.push_back(pick ? picked(*pick, group, instr) : joined(instr.args[3], group));
      }
    } else {
      for (Instr* arg : instr.args) args.push_back(joined(arg, group));
    }
    if (width_ == 2 && instr.ty == Ty::Bool) {
      if (instr.op == Op::Not) return emit(Op::Xor, Ty::I64x2, {args[0], same(-1)}, instr);
      return emit(*comparisonOfPairs(instr), Ty::I64x2, std::move(args), instr);
    }
    Ty ty = instr.op == Op::ItemSet ? Ty::Void : typeOf(instr.ty);
    Instr* both = emit(instr.op, ty, std::move(args), instr);
    both->type = instr.type;
    return both;
  }

  Instr* picked(const Pick& pick, const Group& group, const Instr& like) {
    Instr* mask = joined(pick.condition, group);
    Instr *yes = joined(pick.yes, group), *no = joined(pick.no, group);
    Op op = width_ == 1 ? Op::Select : Op::PairSelect;
    return emit(op, typeOf(pick.yes->ty), {mask, yes, no}, like);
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

  Instr* joined(Instr* value, const Group& group) {
    auto changing = group.values.find(value);
    return changing != group.values.end() ? changing->second : spread(value);
  }

  // --- Sums ---

  // A pair does not choose between two sums, but what is added to a sum: with 0 in place of what
  // is not, that is one instruction.
  using Gains = std::unordered_map<const Instr*, Gain>;

  // What has been added between the phi and `value`.
  Gain gainOf(const Instr* value, const Instr* phi, const Group& group, Gains& known) {
    if (value == phi) return {};
    if (auto found = known.find(value); found != known.end()) return found->second;
    Gain gain;
    if (auto pick = old_.pickOf(value)) {
      Gain yes = gainOf(pick->yes, phi, group, known), no = gainOf(pick->no, phi, group, known);
      gain = choose(joined(pick->condition, group), yes, no, *value);
    } else {
      bool isFirst = old_.belongsTo(value->args[0], phi);
      Instr* item = value->args[isFirst ? 1 : 0];
      Gain more{joined(item, group), value->op == Op::Sub, item->isConst() && item->imm == 1};
      gain = plus(gainOf(value->args[isFirst ? 0 : 1], phi, group, known), more, *value);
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

  // The sum of a group after these rounds.
  Instr* nextSum(size_t i, const Group& group) {
    const Total& total = old_.totals[i];
    if (width_ == 1) return joined(total.last, group);
    Gains known;
    Gain gain = gainOf(total.last, total.phi, group, known);
    if (!gain.value) return group.totals[i];
    Op op = gain.isNegative ? Op::Sub : Op::Add;
    return emit(op, Ty::I64x2, {group.totals[i], gain.value}, *total.phi);
  }

  // Each group adds up its own rounds. After the loop, all of that comes together.
  Instr* finishSum(size_t i) {
    const Total& total = old_.totals[i];
    Instr* all = nullptr;
    for (const Group& group : groups_) {
      Instr* next = group.nextTotals[i];
      all = all ? after(Op::Add, typeOf(Ty::I64), {all, next}, total) : next;
    }
    if (width_ == 2) all = after(Op::AddHalves, Ty::I64, {all}, total);
    Instr* start = fast_.start(i);
    bool isZero = start->isConst() && start->imm == 0;
    return isZero ? all : after(Op::Add, Ty::I64, {start, all}, total);
  }

  // --- The best number ---

  Instr* nextBest(size_t i, const Group& group) {
    const Total& total = old_.totals[i];
    if (width_ == 1) return joined(total.last, group);
    Instr* next = group.totals[i];
    for (Instr* item : total.items) {
      next = emit(bestOf(total), next->ty, {joined(item, group), next}, *total.phi);
    }
    return next;
  }

  static Op bestOf(const Total& total) {
    return total.kind == Total::Largest ? Op::PairMax : Op::PairMin;
  }

  // Of two single numbers behind the loop.
  Instr* better(Instr* a, Instr* b, const Total& total) {
    std::vector<Instr*> compared = {a, b};
    if (total.kind == Total::Smallest) std::swap(compared[0], compared[1]);
    Instr* takesB = after(a->ty == Ty::F64 ? Op::FLt : Op::Lt, Ty::Bool, compared, total);
    return after(Op::Select, a->ty, {takesB, b, a}, total);
  }

  Instr* finishBest(size_t i) {
    const Total& total = old_.totals[i];
    Ty ty = total.phi->ty;
    Instr* all = nullptr;
    for (const Group& group : groups_) {
      Instr* next = group.nextTotals[i];
      if (!all) {
        all = next;
      } else {
        all = width_ == 1 ? better(all, next, total)
                          : after(bestOf(total), next->ty, {next, all}, total);
      }
    }
    if (width_ == 2) {
      Instr* first = after(Op::Half, ty, {all}, total);
      Instr* second = after(Op::Half, ty, {all}, total);
      second->imm = 1;
      all = better(first, second, total);
    }
    if (ty == Ty::F64) {
      Instr* isUnclear = isUnclearZero(i, all);
      Instr* yes = fast_.constant(Ty::Bool, 1);
      again_ = again_ ? after(Op::Select, Ty::Bool, {again_, yes, isUnclear}, total) : isUnclear;
    }
    return all;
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
  int width_;  // rounds in a group
  std::vector<Group> groups_;
  bool isGroupByGroup_;
  FastLoop fast_;
  std::unordered_map<const Instr*, Instr*> steady_;  // the copies of what runs early
  std::unordered_map<const Instr*, Instr*> spread_;  // the same value for a whole group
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

void vectorizeLoops(ir::Function& function, const PassOptions& options) {
  MemoryKinds kinds(function);
  ir::Dominators dominators(function);
  Nulls nulls(function, dominators);
  Facts facts(function);
  std::vector<Candidate> loops;
  for (const auto& block : function.blocks) {
    auto loop = findLoop(block.get());
    if (!loop) continue;
    Candidate candidate(*loop, kinds, nulls, options.comparesPairsOfInts);
    if (candidate.fits(facts)) loops.push_back(std::move(candidate));
  }
  for (const Candidate& loop : loops) Writer(function, loop, options.pairRegisters).run();
  function.removeUnreachable();
}

}  // namespace loonie::opt
