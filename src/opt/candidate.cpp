#include "opt/candidate.h"

#include <algorithm>

#include "opt/selects.h"

namespace loonie::opt {

using ir::Block;
using ir::Instr;
using ir::Op;
using ir::Ty;

namespace {

constexpr size_t kLongest = 80;  // instructions in the loop

// What pairs can do as well.
bool isWorkForPairs(const Instr& instr) {
  switch (instr.op) {
    case Op::Add:
    case Op::Sub:
    case Op::And:
    case Op::Or:
    case Op::Xor: return instr.ty == Ty::I64;
    case Op::FAdd:
    case Op::FSub:
    case Op::FMul:
    case Op::FDiv:
    case Op::FNeg:
    case Op::FSqrt: return instr.ty == Ty::F64;
    case Op::Not: return true;
    default: return false;
  }
}

// Of a float or an int. A char or a bool takes only one byte.
bool isNumber(const Instr& access, Ty ty) {
  return ty == Ty::F64 || (ty == Ty::I64 && access.type->itemKind() == ItemKind::Word);
}
bool isLoad(const Instr& instr) { return instr.op == Op::ItemGet && isNumber(instr, instr.ty); }
bool isStore(const Instr& instr) {
  return instr.op == Op::ItemSet && isNumber(instr, instr.args[3]->ty);
}

}  // namespace

std::optional<Op> comparisonOfPairs(const Instr& instr) {
  switch (instr.op) {
    case Op::Lt:
    case Op::FLt: return Op::PairLt;
    case Op::Le:
    case Op::FLe: return Op::PairLe;
    case Op::FEq: return Op::PairEq;
    case Op::Eq: return instr.args[0]->ty == Ty::I64 ? std::optional(Op::PairEq) : std::nullopt;
    default: return std::nullopt;
  }
}

bool Candidate::fits(Facts& facts) {
  if (!lineUp() || instrs_.size() > kLongest) return false;
  if (isInside(loop.end) && !loop.end->isConst()) return false;
  if (!std::ranges::all_of(instrs_, [&](Instr* instr) { return classify(instr); })) return false;
  if (std::ranges::none_of(work, [](auto* instr) { return isLoad(*instr) || isStore(*instr); })) {
    return false;
  }
  if (!std::ranges::all_of(totals, [&](Total& total) { return understand(total); })) return false;
  // Nobody else may look at a value before its last round.
  if (owner_.size() != carried_.size()) return false;
  if ((stores_.empty() && totals.empty()) || !findOverlaps()) return false;
  bool hasPicks = std::ranges::any_of(stores_, [&](auto* store) { return picks_.contains(store); });
  // Another store could be to the same item, and then the old one is not what is there.
  if (hasPicks && stores_.size() > 1) return false;
  if (needsSingles) {
    if (!hasPicks && (totals.empty() || !stores_.empty())) return false;
    std::erase_if(instrs_, [&](const Instr* instr) {
      return !isWork_.contains(instr) && (!carried_.contains(instr) || owner_.at(instr) == instr);
    });
    work = instrs_;
  }
  // All questions come before the first change.
  loop.learnLimits(facts);
  for (const Instr* instr : early) {
    if (instr->op != Op::CheckIndex || isInside(instr->args[0])) continue;
    if (facts.lowest(instr->args[0], loop.entry()) >= 0) neverNegative.insert(instr->args[0]);
  }
  return true;
}

std::optional<int64_t> Candidate::offsetOf(const Instr* instr) const {
  auto found = offsets_.find(instr);
  return found == offsets_.end() ? std::nullopt : std::optional(found->second);
}

bool Candidate::belongsTo(const Instr* value, const Instr* phi) const {
  auto found = owner_.find(value);
  return found != owner_.end() && found->second == phi;
}

std::optional<Pick> Candidate::pickOf(const Instr* instr) const {
  if (instr->op == Op::Select) return Pick{instr->args[0], instr->args[1], instr->args[2]};
  auto found = picks_.find(instr);
  return found == picks_.end() ? std::nullopt : std::optional(found->second);
}

int Candidate::pairsAtOnce(int groups) const {
  std::unordered_map<const Instr*, const Instr*> lastUser;  // null: a total, after all the work
  std::unordered_set<const Instr*> steady;
  for (const Instr* instr : instrs_) {
    bool isForTotal = carried_.contains(instr) && owner_.at(instr) != instr;
    if (!isForTotal && !isWork_.contains(instr)) continue;
    for (const Instr* arg : pairsFor(instr)) {
      if (isWork_.contains(arg)) {
        const Instr*& last = lastUser.try_emplace(arg, instr).first->second;
        if (last) last = isForTotal ? nullptr : instr;
      } else if (!carried_.contains(arg)) {
        steady.insert(arg);
      }
    }
  }
  int alive = 0, most = 0;  // of one group
  for (const Instr* instr : work) {
    for (const Instr* arg : pairsFor(instr)) {
      auto last = lastUser.find(arg);
      if (last == lastUser.end() || last->second != instr) continue;
      lastUser.erase(last);
      --alive;
    }
    if (instr->ty != Ty::Void) ++alive;
    most = std::max(most, alive);
  }
  return groups * (static_cast<int>(totals.size()) + most) + static_cast<int>(steady.size());
}

bool Candidate::lineUp() {
  Block* block = loop.header;
  addBlock(block);
  while (block != loop.last) {
    Choice choice = findChoice(*block);
    if (!choice.after || choice.after->preds.size() != 2 || inside_.contains(choice.after)) {
      return false;
    }
    const Block* from[2];
    for (int way : {0, 1}) {
      from[way] = choice.detours[way] ? choice.detours[way] : block;
      if (!choice.detours[way]) continue;
      addBlock(choice.detours[way]);
      skipped_.insert(choice.detours[way]);
    }
    for (const Instr* phi : choice.after->instrs) {
      if (phi->op != Op::Phi) break;
      bool isSwapped = choice.after->preds[0] != from[0];
      picks_[phi] = {block->terminator()->args[0], phi->args[isSwapped], phi->args[!isSwapped]};
    }
    block = choice.after;
    addBlock(block);
  }
  return true;
}

void Candidate::addBlock(Block* block) {
  loop.blocks.push_back(block);
  inside_.insert(block);
  instrs_.insert(instrs_.end(), block->instrs.begin(), block->instrs.end() - 1);
}

bool Candidate::classify(Instr* instr) {
  if (instr == loop.counter) {
    offsets_[instr] = 0;
    return true;
  }
  if (instr->op == Op::Phi && instr->block == loop.header) {  // a value from the round before
    size_t back = loop.header->preds[0] == loop.last ? 0 : 1;
    totals.push_back({.phi = instr, .last = instr->args[back]});
    carried_.insert(instr);
    owner_[instr] = instr;
    return instr->ty == Ty::I64 || instr->ty == Ty::F64;
  }
  if (instr == loop.last->terminator()->args[0]) return true;
  auto operands = operandsOf(instr);
  if (std::ranges::any_of(operands, [&](auto* arg) { return carried_.contains(arg); })) {
    return carried_.insert(instr).second;  // see understand()
  }
  if (canRunEarly(*instr)) {
    isEarly_.insert(instr);
    early.push_back(instr);
    if (isLoad(*instr)) loads_.push_back(instr);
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
  if (isLoad(*instr) || isStore(*instr)) {
    if (!isSteady(instr->args[0]) || !isSteady(instr->args[1])) return false;
    if (!offsetOf(instr->args[2])) return false;
    if (instr->op == Op::ItemSet && !isPairOrSteady(instr->args[3])) return false;
    if (skipped_.contains(instr->block)) {
      // If only some rounds get here, the index may be out of range for the others.
      bool isFine = isStore(*instr) ? storeAlways(instr) : instr->args[2]->op == Op::CheckIndex;
      if (!isFine) return false;
    }
    (instr->op == Op::ItemSet ? stores_ : loads_).push_back(instr);
  } else if (isWorkForPairs(*instr) || comparisonOfPairs(*instr) || pickOf(instr) ||
             instr->op == Op::Mul) {
    if (instr->ty == Ty::Ref) return false;
    bool comparesInts = comparisonOfPairs(*instr) && instr->args[0]->ty == Ty::I64;
    // NEON and SSE2, which every arm64 and x86-64 processor has, have no multiplication for ints
    // of 64 bits. SSE2 cannot compare them.
    needsSingles |= instr->op == Op::Mul || (comparesInts && !comparesInts_);
    if (!std::ranges::all_of(operands, [&](auto* arg) { return isPairOrSteady(arg); })) {
      return false;
    }
  } else if (instr->op != Op::IntToFloat || !offsetOf(instr->args[0])) {
    return false;
  }
  isWork_.insert(instr);
  work.push_back(instr);
  return true;
}

bool Candidate::storeAlways(const Instr* store) {
  const Block* from = store->block->preds[0];
  Instr* condition = from->terminator()->args[0];
  // One that never changes is easy to guess, so there the store is better left out.
  if (!isWork_.contains(condition)) return false;
  auto old = std::ranges::find_if(loads_, [&](const Instr* load) {
    return load->args[0] == store->args[0] && offsetOf(load->args[2]) == offsetOf(store->args[2]) &&
           !skipped_.contains(load->block);
  });
  if (old == loads_.end()) return false;
  bool isForYes = from->succs[0] == store->block;
  Instr* item = store->args[3];
  picks_[store] = isForYes ? Pick{condition, item, *old} : Pick{condition, *old, item};
  return true;
}

std::vector<Instr*> Candidate::operandsOf(const Instr* instr) const {
  auto pick = pickOf(instr);
  return pick ? std::vector{pick->condition, pick->yes, pick->no} : instr->args;
}

std::vector<Instr*> Candidate::pairsFor(const Instr* instr) const {
  if (instr->op == Op::ItemGet || instr->op == Op::IntToFloat) return {};
  if (instr->op == Op::ItemSet && !pickOf(instr)) return {instr->args[3]};
  return operandsOf(instr);
}

bool Candidate::isPairOrSteady(const Instr* instr) const {
  return isSteady(instr) || isWork_.contains(instr);
}

bool Candidate::understand(Total& total) {
  if (total.last == total.phi) return false;
  auto pick = pickOf(total.last);
  if (pick && carried_.contains(pick->condition)) return isBest(total.last, total);
  return total.phi->ty == Ty::I64 && isSum(total.last, total.phi);
}

bool Candidate::isSum(Instr* value, Instr* phi) {
  if (auto found = owner_.find(value); found != owner_.end()) return found->second == phi;
  if (!isInside(value)) return false;
  bool fits = false;
  if (auto pick = pickOf(value)) {
    fits = isPairOrSteady(pick->condition) && isSum(pick->yes, phi) && isSum(pick->no, phi);
  } else if (value->op == Op::Add || value->op == Op::Sub) {
    fits = isPairOrSteady(value->args[1]) && isSum(value->args[0], phi);
    if (value->op == Op::Add && !fits) {
      fits = isPairOrSteady(value->args[0]) && isSum(value->args[1], phi);
    }
  }
  if (fits) owner_[value] = phi;
  return fits;
}

bool Candidate::isBest(Instr* value, Total& total) {
  if (value == total.phi) return true;
  auto pick = pickOf(value);
  if (!pick || !owner_.try_emplace(value, total.phi).second) return false;
  Instr* condition = pick->condition;
  for (; condition->op == Op::Not; condition = condition->args[0]) {
    owner_[condition] = total.phi;
    std::swap(pick->yes, pick->no);
  }
  bool isFloat = value->ty == Ty::F64;
  bool isStrict = condition->op == (isFloat ? Op::FLt : Op::Lt);
  if (!isStrict && condition->op != (isFloat ? Op::FLe : Op::Le)) return false;
  needsSingles |= !isFloat && !comparesInts_;
  owner_[condition] = total.phi;
  const auto& compared = condition->args;
  if (!(compared[0] == pick->yes && compared[1] == pick->no) &&
      !(compared[0] == pick->no && compared[1] == pick->yes)) {
    return false;
  }
  bool takesYes = isPairOrSteady(pick->yes);
  Instr* item = takesYes ? pick->yes : pick->no;
  if (!isPairOrSteady(item) || !isBest(takesYes ? pick->no : pick->yes, total)) return false;
  auto kind = compared[0] == pick->yes ? Total::Smallest : Total::Largest;
  if (!total.items.empty() && total.kind != kind) return false;
  // A comparison with NaN says no. If the program takes the number then, the next one replaces
  // it again, and the result depends on the order.
  if (isFloat && !takesYes) return false;
  if (isFloat && !stores_.empty()) return false;  // see Writer::isUnclearZero()
  total.kind = kind;
  total.takesEqualOnes |= !isStrict;
  total.items.push_back(item);
  return true;
}

bool Candidate::canRunEarly(const Instr& instr) const {
  if (!std::ranges::all_of(instr.args, [&](const Instr* arg) { return isSteady(arg); })) {
    return false;
  }
  switch (instr.op) {
    case Op::Const:
    case Op::Add:
    case Op::Sub:
    case Op::Mul:
    case Op::Select:
    case Op::CheckIndex: return true;
    case Op::ItemGet:
      if (instr.args[2]->op != Op::CheckIndex) return false;
      // What if the loop writes to the same item? See findOverlaps().
      if (isLoad(instr)) return true;
      break;
    case Op::ArrayLen:
    case Op::ArrayData:
      if (nulls_.canBeNull(instr.args[0], loop.outside)) return false;
      break;
    default: return isWorkForPairs(instr) || comparisonOfPairs(instr);
  }
  int kind = kinds_.of(instr);
  return std::ranges::none_of(instrs_, [&](const Instr* other) {
    return kinds_.mayWrite(*other, kind);
  });
}

bool Candidate::findOverlaps() {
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

}  // namespace loonie::opt
