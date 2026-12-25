#include "opt/fast_loop.h"

#include <algorithm>
#include <map>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "opt/simplify.h"

namespace loonie::opt {

using ir::Block;
using ir::Instr;
using ir::Op;
using ir::Ty;

std::optional<CountedLoop> CountedLoop::find(Block* header, Block* last) {
  if (header->preds.size() != 2 || last->succs.size() != 2 || last->succs[0] != header) {
    return std::nullopt;
  }
  size_t back = header->preds[0] == last ? 0 : 1;
  Block* outside = header->preds[1 - back];
  const Instr* test = last->terminator()->args[0];
  if (header->preds[back] != last || outside == last || last->succs[1] == header) {
    return std::nullopt;
  }
  if (test->op != Op::Lt || test->args[0]->op != Op::Add) return std::nullopt;
  const Instr* next = test->args[0];
  Instr* counter = next->args[0];
  const Instr* step = next->args[1];
  if (counter->op != Op::Phi || counter->block != header || counter->args[back] != next ||
      !step->isConst() || step->imm != 1) {
    return std::nullopt;
  }
  return CountedLoop{header, last, outside, counter, counter->args[1 - back], test->args[1]};
}

Facts::Point CountedLoop::entry() const {
  return {outside, static_cast<int>(outside->instrs.size()) - 1, header};
}

void CountedLoop::learnLimits(Facts& facts) {
  lowestStart = facts.lowest(start, entry());
  lowestEnd = facts.lowest(end, entry());
}

bool addPhisBehindLoops(ir::Function& function, const ir::Dominators& dominators) {
  std::unordered_map<const Instr*, Instr*> phis;
  std::vector<Instr*> inOrder;  // so that the code is the same every time
  // The inner loops first: a value can be the last one of an inner and of an outer loop.
  for (auto header = function.blocks.rbegin(); header != function.blocks.rend(); ++header) {
    for (Block* last : (*header)->preds) {
      if (!CountedLoop::find(header->get(), last) || last->succs[1]->preds.size() != 1) continue;
      size_t back = (*header)->preds[0] == last ? 0 : 1;
      for (const Instr* phi : (*header)->instrs) {
        if (phi->op != Op::Phi) break;
        Instr* value = phi->args[back];
        if (value->isConst() || phis.contains(value)) continue;
        Instr* behind = function.create(Op::Phi, value->ty, {value}, 0, value->loc);
        behind->inlinedAt = value->inlinedAt;
        behind->block = last->succs[1];
        phis[value] = behind;
        inOrder.push_back(behind);
      }
    }
  }
  for (const auto& block : function.blocks) {
    for (Instr* instr : block->instrs) {
      for (size_t i = 0; i < instr->args.size(); ++i) {
        auto found = phis.find(instr->args[i]);
        if (found == phis.end()) continue;
        // A phi needs its value at the end of the block that it comes from.
        const Block* user = instr->op == Op::Phi ? block->preds[i] : block.get();
        if (dominators.dominates(found->second->block, user)) instr->args[i] = found->second;
      }
    }
  }
  for (Instr* phi : inOrder) phi->block->instrs.insert(phi->block->instrs.begin(), phi);
  return !inOrder.empty();
}

std::optional<int64_t> offsetFromCounter(
    const Instr& instr, const std::unordered_map<const Instr*, int64_t>& offsets) {
  if (instr.op != Op::Add || !instr.args[1]->isConst()) return std::nullopt;
  auto base = offsets.find(instr.args[0]);
  int64_t by = instr.args[1]->imm;
  if (base == offsets.end() || by < -kFarthest || by > kFarthest) return std::nullopt;
  int64_t offset = base->second + by;
  return -kFarthest <= offset && offset <= kFarthest ? std::optional(offset) : std::nullopt;
}

FastLoop::FastLoop(ir::Function& function, const CountedLoop& loop, int64_t rounds,
                   std::vector<Instr*> others, int64_t least)
    : function_(function), loop_(loop), rounds_(rounds), front_(function.addBlock()),
      joined_(function.addBlock()), old_(std::move(others)) {
  old_.insert(old_.begin(), loop.counter);
  // Not loop.outside and loop.start: another fast loop may have changed what comes before.
  size_t back = loop.header->preds[0] == loop.last ? 0 : 1;
  for (const Instr* phi : old_) {
    starts_.push_back(phi->args[1 - back]);
    lasts_.push_back(phi->args[back]);
    inJoined_.push_back(emit(joined_, Op::Phi, phi->ty, {}, *phi));
  }
  canFinish_ = findCanFinish();
  redirect(loop.header->preds[1 - back], loop.header, front_, [](const Instr*) { return nullptr; });

  least = std::max(least, rounds_ + (canFinish_ ? 0 : 1));
  Instr* start = starts_[0];
  Instr* end = inFront(loop_.end);
  isLongEnough_ = start->isConst() && 0 <= start->imm && start->imm <= kFarthest;
  if (isLongEnough_) {
    require(prepare(Op::Le, Ty::Bool, {number(start->imm + least), end}, *loop.counter));
  } else {
    // If the difference does not fit, this can be wrong.
    Instr* length = prepare(Op::Sub, Ty::I64, {end, start}, *loop.counter);
    require(prepare(Op::Le, Ty::Bool, {number(least), length}, *loop.counter));
  }
}

bool FastLoop::findCanFinish() const {
  std::unordered_set<const Block*> inside(loop_.blocks.begin(), loop_.blocks.end());
  const Block* behind = loop_.last->succs[1];
  size_t edge = std::ranges::find(behind->preds, loop_.last) - behind->preds.begin();
  for (const auto& block : function_.blocks) {
    if (inside.contains(block.get())) continue;
    for (const Instr* instr : block->instrs) {
      for (size_t i = 0; i < instr->args.size(); ++i) {
        if (!inside.contains(instr->args[i]->block)) continue;
        bool isOnEdge = block.get() == behind && instr->op == Op::Phi && i == edge;
        if (!isOnEdge || !std::ranges::count(lasts_, instr->args[i])) return false;
      }
    }
  }
  return true;
}

Instr* FastLoop::emit(Block* block, Op op, Ty ty, std::vector<Instr*> args, const Instr& like) {
  Instr* instr = function_.append(block, op, ty, std::move(args), 0, like.loc);
  instr->inlinedAt = like.inlinedAt;
  return instr;
}

Instr* FastLoop::prepare(Op op, Ty ty, std::vector<Instr*> args, const Instr& like) {
  Instr* instr = function_.create(op, ty, std::move(args), 0, like.loc);
  instr->inlinedAt = like.inlinedAt;
  instr->block = front_;
  auto makeConst = [&](Ty type, int64_t bits) { return constant(type, bits); };
  if (Instr* known = simplify(*instr, makeConst)) return known;
  front_->instrs.push_back(instr);
  return instr;
}

Instr* FastLoop::constant(Ty ty, int64_t bits) {
  return function_.append(front_, Op::Const, ty, {}, bits);
}

void FastLoop::require(Instr* condition) {
  if (condition->isConst() && condition->imm) return;
  emit(front_, Op::Branch, Ty::Void, {condition}, *condition);
  Block* next = function_.addBlock();
  connect(front_, next);
  connect(front_, joined_);
  for (size_t i = 0; i < old_.size(); ++i) inJoined_[i]->args.push_back(starts_[i]);
  front_ = next;
}

Instr* FastLoop::findLast(const std::vector<IndexCheck>& checks) {
  const Instr& at = *loop_.counter;
  int64_t lowest = 0;
  std::map<Instr*, int64_t, decltype([](auto* a, auto* b) { return a->id < b->id; })> farthest;
  for (auto [length, offset] : checks) {
    lowest = std::max(lowest, -offset);
    auto [entry, isNew] = farthest.try_emplace(length, offset);
    if (!isNew) entry->second = std::max(entry->second, offset);
  }
  if (loop_.lowestStart < lowest) {
    require(prepare(Op::Le, Ty::Bool, {number(lowest), starts_[0]}, at));
  }
  // A loop with its test at the end can start with a counter that is not below the end. With
  // this, no difference below can overflow, because the start is not negative.
  if (loop_.lowestEnd < 0 && !isLongEnough_) {
    require(prepare(Op::Lt, Ty::Bool, {starts_[0], inFront(loop_.end)}, at));
  }
  auto minus = [&](Instr* value, int64_t by) {
    return prepare(Op::Add, Ty::I64, {value, number(-by)}, at);
  };
  Instr* last = minus(inFront(loop_.end), rounds_ + (canFinish_ ? 0 : 1));
  for (auto [length, offset] : farthest) {
    Instr* other = minus(inFront(length), rounds_ + offset);
    Instr* isLess = prepare(Op::Lt, Ty::Bool, {other, last}, at);
    last = prepare(Op::Select, Ty::I64, {isLess, other, last}, at);
  }
  return last;
}

void FastLoop::begin(const std::vector<IndexCheck>& checks) {
  lastStart_ = findLast(checks);
  if (!checks.empty() || !isLongEnough_) {
    require(prepare(Op::Le, Ty::Bool, {starts_[0], lastStart_}, *loop_.counter));
  }
  body_ = function_.addBlock();
  exit_ = function_.addBlock();
  counter_ = emit(body_, Op::Phi, Ty::I64, {starts_[0]}, *loop_.counter);
}

std::optional<int64_t> FastLoop::findLastCounter() const {
  const Instr* start = starts_[0];
  bool isKnown = isLongEnough_ && lastStart_->isConst() && start->imm <= lastStart_->imm;
  if (!isKnown) return std::nullopt;
  return start->imm + ((lastStart_->imm - start->imm) / rounds_ + 1) * rounds_;
}

void FastLoop::end(std::vector<Instr*> others, Instr* again) {
  const Instr& at = *loop_.counter;
  Instr* step = number(rounds_);
  Instr* end = inFront(loop_.end);
  Instr* no = constant(Ty::Bool, 0);
  Instr* isDone = nullptr;
  if (auto last = findLastCounter(); last && end->isConst()) {
    isDone = constant(Ty::Bool, *last == end->imm);
  }
  emit(front_, Op::Jump, Ty::Void, {}, at);
  connect(front_, body_);

  Instr* next = emit(body_, Op::Add, Ty::I64, {counter_, step}, at);
  setNext(counter_, next);
  Instr* goesOn = emit(body_, Op::Le, Ty::Bool, {next, lastStart_}, at);
  emit(body_, Op::Branch, Ty::Void, {goesOn}, at);
  connect(body_, body_);
  connect(body_, exit_);

  others.insert(others.begin(), next);
  std::vector<Instr*> goOn = others;
  for (size_t i = 0; again && i < others.size(); ++i) {
    goOn[i] = emit(exit_, Op::Select, others[i]->ty, {again, starts_[i], others[i]}, at);
  }
  if (canFinish_) {
    if (!isDone) isDone = emit(exit_, Op::Eq, Ty::Bool, {next, end}, at);
    if (again) isDone = emit(exit_, Op::Select, Ty::Bool, {again, no, isDone}, at);
    finish(isDone, others);
  } else {
    emit(exit_, Op::Jump, Ty::Void, {}, at);
  }
  connect(exit_, joined_);
  emit(joined_, Op::Jump, Ty::Void, {}, at);
  connect(joined_, loop_.header);
  for (size_t i = 0; i < old_.size(); ++i) {
    inJoined_[i]->args.push_back(goOn[i]);
    old_[i]->args.push_back(inJoined_[i]);
  }
}

void FastLoop::finish(Instr* isDone, const std::vector<Instr*>& others) {
  const Instr& at = *loop_.counter;
  // A new block for the way out of both loops, so the one behind it has as many ways in as before.
  Block* out = function_.addBlock();
  Block* behind = loop_.last->succs[1];
  size_t edge = std::ranges::find(behind->preds, loop_.last) - behind->preds.begin();
  std::vector<Instr*> phis;
  for (size_t i = 0; i < old_.size(); ++i) {
    Instr* last = lasts_[i];
    phis.push_back(emit(out, Op::Phi, last->ty, {last, others[i]}, at));
    for (Instr* phi : behind->instrs) {
      if (phi->op == Op::Phi && phi->args[edge] == last) phi->args[edge] = phis[i];
    }
  }
  emit(out, Op::Jump, Ty::Void, {}, at);
  loop_.last->succs[1] = out;
  out->preds = {loop_.last};
  behind->preds[edge] = out;
  out->succs = {behind};

  emit(exit_, Op::Branch, Ty::Void, {isDone}, at);
  connect(exit_, out);
}

}  // namespace loonie::opt
