#include "opt/fast_loop.h"

#include <algorithm>
#include <map>
#include <utility>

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

std::optional<int64_t> offsetFromCounter(
    const Instr& instr, const std::unordered_map<const Instr*, int64_t>& offsets) {
  if (instr.op != Op::Add || !instr.args[1]->isConst()) return std::nullopt;
  auto base = offsets.find(instr.args[0]);
  int64_t by = instr.args[1]->imm;
  if (base == offsets.end() || by < -kFarthest || by > kFarthest) return std::nullopt;
  int64_t offset = base->second + by;
  return -kFarthest <= offset && offset <= kFarthest ? std::optional(offset) : std::nullopt;
}

FastLoop::FastLoop(ir::Function& function, const CountedLoop& loop, std::vector<Instr*> others)
    : function_(function), loop_(loop), front_(function.addBlock()), joined_(function.addBlock()),
      old_(std::move(others)) {
  old_.insert(old_.begin(), loop.counter);
  size_t entry = loop.header->preds[0] == loop.outside ? 0 : 1;
  for (const Instr* phi : old_) {
    starts_.push_back(phi->args[entry]);
    inJoined_.push_back(emit(joined_, Op::Phi, phi->ty, {}, *phi));
  }
  redirect(loop.outside, loop.header, front_, [](const Instr*) { return nullptr; });
}

Instr* FastLoop::emit(Block* block, Op op, Ty ty, std::vector<Instr*> args, const Instr& like) {
  Instr* instr = function_.append(block, op, ty, std::move(args), 0, like.loc);
  instr->inlinedAt = like.inlinedAt;
  return instr;
}

Instr* FastLoop::constant(Ty ty, int64_t bits) {
  return function_.append(front_, Op::Const, ty, {}, bits);
}

void FastLoop::require(Instr* condition) {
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
    require(emit(front_, Op::Le, Ty::Bool, {number(lowest), loop_.start}, at));
  }
  // A loop with its test at the end can start with a counter that is not below the end. With
  // this, no difference below can overflow, because the start is not negative.
  if (loop_.lowestEnd < 0) {
    require(emit(front_, Op::Lt, Ty::Bool, {loop_.start, inFront(loop_.end)}, at));
  }
  auto minus = [&](Instr* value, int64_t by) {
    return emit(front_, Op::Add, Ty::I64, {value, number(-by)}, at);
  };
  Instr* last = minus(inFront(loop_.end), rounds_ + 1);  // one round is for the old loop
  for (auto [length, offset] : farthest) {
    Instr* other = minus(inFront(length), rounds_ + offset);
    Instr* isLess = emit(front_, Op::Lt, Ty::Bool, {other, last}, at);
    last = emit(front_, Op::Select, Ty::I64, {isLess, other, last}, at);
  }
  return last;
}

void FastLoop::begin(int64_t rounds, const std::vector<IndexCheck>& checks) {
  rounds_ = rounds;
  lastStart_ = findLast(checks);
  require(emit(front_, Op::Le, Ty::Bool, {loop_.start, lastStart_}, *loop_.counter));
  body_ = function_.addBlock();
  exit_ = function_.addBlock();
  counter_ = emit(body_, Op::Phi, Ty::I64, {loop_.start}, *loop_.counter);
}

void FastLoop::end(std::vector<Instr*> others, Instr* again) {
  const Instr& at = *loop_.counter;
  Instr* step = number(rounds_);
  emit(front_, Op::Jump, Ty::Void, {}, at);
  connect(front_, body_);

  Instr* next = emit(body_, Op::Add, Ty::I64, {counter_, step}, at);
  setNext(counter_, next);
  Instr* goesOn = emit(body_, Op::Le, Ty::Bool, {next, lastStart_}, at);
  emit(body_, Op::Branch, Ty::Void, {goesOn}, at);
  connect(body_, body_);
  connect(body_, exit_);

  others.insert(others.begin(), next);
  for (size_t i = 0; again && i < others.size(); ++i) {
    others[i] = emit(exit_, Op::Select, others[i]->ty, {again, starts_[i], others[i]}, at);
  }
  emit(exit_, Op::Jump, Ty::Void, {}, at);
  connect(exit_, joined_);
  emit(joined_, Op::Jump, Ty::Void, {}, at);
  connect(joined_, loop_.header);
  for (size_t i = 0; i < old_.size(); ++i) {
    inJoined_[i]->args.push_back(others[i]);
    old_[i]->args.push_back(inJoined_[i]);
  }
}

}  // namespace loonie::opt
