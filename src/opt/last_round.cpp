#include "opt/last_round.h"

#include <algorithm>
#include <map>
#include <optional>
#include <ranges>
#include <unordered_map>
#include <utility>
#include <vector>

#include "ir/dominators.h"
#include "ir/loops.h"
#include "opt/memory.h"
#include "opt/names.h"
#include "opt/rewrite.h"

namespace loonie::opt {
namespace {

using ir::Block;
using ir::Instr;
using ir::Op;

// Each of these needs a register for as long as the loop runs.
constexpr size_t kMostCarried = 6;
// Every read is compared with every write.
constexpr size_t kLargestLoop = 400;

// An index, taken apart: values with a factor each, and a constant. Like the ints of a program, it
// wraps around. Two of them with the same values and another constant are never equal.
struct Sum {
  std::map<const Instr*, uint64_t> terms;
  uint64_t offset = 0;
  bool operator==(const Sum&) const = default;

  void add(const Instr* value, uint64_t factor, int depth = 0) {
    constexpr int kDeepest = 6;  // each step can have two parts
    const std::vector<Instr*>& args = value->args;
    Op op = value->op;
    if (op == Op::Const) {
      offset += factor * static_cast<uint64_t>(value->imm);
    } else if (op == Op::CheckIndex) {
      add(args[0], factor, depth);
    } else if (op == Op::Add && depth < kDeepest) {
      add(args[0], factor, depth + 1);
      add(args[1], factor, depth + 1);
    } else if (op == Op::Sub && depth < kDeepest) {
      add(args[0], factor, depth + 1);
      add(args[1], -factor, depth + 1);
    } else if ((terms[value] += factor) == 0) {
      terms.erase(value);
    }
  }
};

// Where an instruction reads or writes: in which object, and which item or field.
struct Place {
  const Instr* object;  // null for a global variable
  Sum index;
  uint64_t width;  // a pair is this item or field and the next one

  bool operator==(const Place&) const = default;
};

bool isRead(Op op) {
  return op == Op::ItemGet || op == Op::FieldGet || op == Op::CellGet || op == Op::GlobalGet;
}
bool isWrite(Op op) {
  return op == Op::ItemSet || op == Op::FieldSet || op == Op::CellSet || op == Op::GlobalSet;
}
// What is in this place afterwards.
Instr* contentOf(Instr* access) { return isWrite(access->op) ? access->args.back() : access; }

Place placeOf(const Instr& access) {
  bool isGlobal = access.op == Op::GlobalGet || access.op == Op::GlobalSet;
  Place place{isGlobal ? nullptr : access.args[0], {}, 1};
  if (access.op == Op::ItemGet || access.op == Op::ItemSet) place.index.add(access.args[2], 1);
  if (access.op == Op::FieldGet || access.op == Op::FieldSet) {
    place.index.offset = static_cast<uint64_t>(access.imm);
  }
  ir::Ty content = isWrite(access.op) ? access.args.back()->ty : access.ty;
  if (ir::isPair(content)) place.width = 2;
  return place;
}

// A result that takes longer than to copy a register.
bool isWork(Op op) {
  switch (op) {
    case Op::Mul:
    case Op::MulHigh:
    case Op::Div:
    case Op::Mod:
    case Op::FAdd:
    case Op::FSub:
    case Op::FMul:
    case Op::FDiv:
    case Op::FSqrt:
    case Op::IntToFloat: return true;
    default: return false;
  }
}

// Whether it does no harm to compute this where the program would not have done it. What looks at
// an object relies on a check in front of it, and so does a division.
bool isHarmless(const Instr& instr) {
  if (!instr.has(ir::kPure)) return false;
  if (instr.op == Op::Div || instr.op == Op::Mod) {
    return instr.args[1]->isConst() && instr.args[1]->imm != 0;
  }
  return std::ranges::none_of(instr.args, [](const Instr* arg) { return arg->ty == ir::Ty::Ref; });
}

// One loop without any loops inside.
class Round {
 public:
  // `blocks` are those of the loop in an order where every value comes before its uses. The loop is
  // entered from `outside`, and every round ends in `last`.
  Round(ir::Function& function, const std::vector<Block*>& blocks, Block* outside, Block* last,
        const ir::Dominators& dominators, const MemoryKinds& memory)
      : function_(function), header_(blocks.front()), outside_(outside), last_(last),
        dominators_(dominators), names_(dominators), memory_(memory) {
    for (const Block* block : blocks) {
      for (Instr* instr : block->instrs) {
        order_.emplace(instr, order_.size());
        instrs_.push_back(instr);
        if (instr->has(ir::kWrite | ir::kCall)) writes_.push_back(instr);
      }
    }
    // What the first round starts with, whatever happens. Nobody can tell whether it was done
    // in front of the loop.
    for (Instr* instr : header_->instrs) {
      if (instr->op != Op::Phi && !instr->has(ir::kPure | ir::kRead | ir::kGuard)) break;
      start_.push_back(instr);
    }
  }

  // Values that the last round had already, or null.
  struct Known {
    Instr* now;   // computed again
    Instr* last;  // what the round before has for it
  };
  std::vector<Known> find() {
    std::vector<Known> found;
    size_t before;
    do {  // one can follow from another that stands behind it
      before = found.size();
      for (Instr* instr : instrs_) {
        if (next_.contains(instr)) continue;
        Instr* last = nullptr;
        if (isRead(instr->op)) last = findContent(*instr);
        if (isWork(instr->op)) last = findResult(*instr);
        if (instr->op == Op::StringByte && isTheSame(*instr)) last = instr;
        if (!last || !canStart(*instr)) continue;
        found.push_back({instr, last});
        next_[instr] = last;
      }
    } while (found.size() > before);
    // Without those that come out of a store, a round has to wait for the one before.
    std::ranges::stable_partition(found, [&](const Known& known) {
      return isRead(known.now->op) && known.last != known.now;
    });
    if (found.size() > kMostCarried) found.resize(kMostCarried);
    return found;
  }

  void carry(const std::vector<Known>& found, Replacements& replacements) {
    if (outside_->succs.size() > 1) outside_ = splitEdge(function_, outside_, header_);
    std::vector<Instr*> phis;
    for (auto [now, last] : found) {
      Instr* first = early(now);
      if (now == last) {  // the same place in every round, and nobody writes to it
        replacements.replace(now, first);
        continue;
      }
      Instr* phi = function_.create(Op::Phi, now->ty, {}, 0, now->loc);
      phi->inlinedAt = now->inlinedAt;
      phi->block = header_;
      for (const Block* pred : header_->preds) phi->args.push_back(pred == last_ ? last : first);
      phis.push_back(phi);
      replacements.replace(now, phi);
    }
    std::vector<Instr*>& header = header_->instrs;
    header.insert(header.begin(), phis.begin(), phis.end());
  }

 private:
  bool isInside(const Instr* value) const { return order_.contains(value); }
  bool isInEveryRound(const Instr* instr) const {
    return dominators_.dominates(instr->block, last_);
  }
  // Whether `a` runs before `b` in every round that has both. No loop is inside, so there is no
  // way back from b to a without a new round.
  bool isBefore(const Instr* a, const Instr* b) const {
    if (a->block == b->block) return order_.at(a) < order_.at(b);
    return dominators_.dominates(a->block, b->block);
  }

  // --- The next round ---

  // What this value is one round later, if that is known at the end of this one. Else null.
  const Instr* next(const Instr* value) const {
    if (!isInside(value) || value->isConst()) return value;
    if (value->op == Op::Phi && value->block == header_) {
      auto way = std::ranges::find(header_->preds, last_) - header_->preds.begin();
      return value->args[way];
    }
    auto known = next_.find(value);
    return known == next_.end() ? nullptr : known->second;
  }

  std::optional<Sum> next(const Sum& sum) const {
    Sum out;
    out.offset = sum.offset;
    for (auto [value, factor] : sum.terms) {
      const Instr* later = next(value);
      if (!later) return std::nullopt;
      out.add(later, factor);
    }
    return out;
  }

  std::optional<Place> next(const Place& place) const {
    const Instr* object = place.object ? next(place.object) : nullptr;
    auto index = next(place.index);
    if ((place.object && !object) || !index) return std::nullopt;
    return Place{object, *index, place.width};
  }

  // --- Results ---

  // Whether every round computes this from the same values.
  bool isTheSame(const Instr& instr) const {
    return std::ranges::all_of(instr.args, [&](const Instr* arg) { return next(arg) == arg; });
  }

  static bool isSame(const Instr* a, const Instr* b) {
    return a == b || (a && a->isConst() && b->isConst() && a->ty == b->ty && a->imm == b->imm);
  }

  Instr* findResult(const Instr& now) const {
    std::vector<const Instr*> args;
    for (const Instr* arg : now.args) args.push_back(next(arg));
    if (std::ranges::find(args, nullptr) != args.end()) return nullptr;
    for (Instr* other : instrs_) {
      if (other->op != now.op || other->ty != now.ty || !isInEveryRound(other)) continue;
      if (std::ranges::equal(args, other->args, isSame)) return other;
      bool canSwap = now.op == Op::Mul || now.op == Op::FMul || now.op == Op::FAdd;
      if (canSwap && std::ranges::equal(args | std::views::reverse, other->args, isSame)) {
        return other;
      }
    }
    return nullptr;
  }

  // --- Memory ---

  // Whether to keep what `access` leaves in a register. A load that waits for a store takes long.
  // Where one load only saves another, it costs a register and a move in every round. With those,
  // the game of life took 8% longer on a Xeon 6975P-C, and an edit distance 3% less on an N2.
  bool isWorthIt(const Instr& access, const Instr& read) const {
    return isWrite(access.op) || &access == &read || (isRead(access.op) && next_.contains(&access));
  }

  // What the round before has written to the place where `read` looks now. Nobody may have changed
  // it since then.
  Instr* findContent(const Instr& read) const {
    Place now = placeOf(read);
    auto last = next(now);
    if (!last) return nullptr;
    for (Instr* access : instrs_) {
      if (!isWorthIt(*access, read)) continue;
      if (memory_.of(*access) != memory_.of(read) || contentOf(access)->ty != read.ty) continue;
      if (!isInEveryRound(access) || placeOf(*access) != *last) continue;
      bool isKept = std::ranges::none_of(writes_, [&](const Instr* write) {
        if (!memory_.mayChange(*write, read)) return false;
        bool before = write == access || isBefore(write, access) || !canTouch(*write, *last);
        bool after = isBefore(&read, write) || !canTouch(*write, now);
        return !before || !after;
      });
      if (isKept) return contentOf(access);
    }
    return nullptr;
  }

  bool canTouch(const Instr& write, const Place& place) const {
    if (!isWrite(write.op)) return true;
    Place other = placeOf(write);
    if (place.object && names_.areDifferent(place.object, other.object)) return false;
    if (place.index.terms != other.index.terms) return true;
    uint64_t behind = other.index.offset - place.index.offset;
    return behind < place.width || -behind < other.width;
  }

  // --- The first round ---

  // Whether `instr` can be computed in front of the loop as well.
  bool canStart(const Instr& instr) const {
    if (!isInside(&instr)) return true;
    if (instr.op == Op::Phi) return instr.block == header_;
    if (!isHarmless(instr) && std::ranges::find(start_, &instr) == start_.end()) return false;
    return std::ranges::all_of(instr.args, [&](const Instr* arg) { return canStart(*arg); });
  }

  // The value of `instr` in the first round, in front of the loop.
  Instr* early(Instr* instr) {
    if (!isInside(instr)) return instr;
    if (instr->op == Op::Phi) {
      auto way = std::ranges::find(header_->preds, outside_) - header_->preds.begin();
      return instr->args[way];
    }
    if (auto known = early_.find(instr); known != early_.end()) return known->second;
    if (!isHarmless(*instr)) {
      // An error that comes first in the program has to come first here.
      for (Instr* guard : start_) {
        if (guard == instr) break;
        if (guard->has(ir::kGuard)) early(guard);
      }
    }
    std::vector<Instr*> args;
    for (Instr* arg : instr->args) args.push_back(early(arg));
    Instr* copy = function_.create(instr->op, instr->ty, args, instr->imm, instr->loc);
    copy->type = instr->type;
    copy->inlinedAt = instr->inlinedAt;
    copy->block = outside_;
    outside_->instrs.insert(outside_->instrs.end() - 1, copy);
    return early_[instr] = copy;
  }

  ir::Function& function_;
  Block* header_;
  Block* outside_;
  Block* last_;
  const ir::Dominators& dominators_;
  Names names_;
  const MemoryKinds& memory_;
  std::vector<Instr*> instrs_, writes_;
  std::unordered_map<const Instr*, size_t> order_;
  std::vector<Instr*> start_;
  std::unordered_map<const Instr*, const Instr*> next_;
  std::unordered_map<const Instr*, Instr*> early_;
};

}  // namespace

void reuseLastRound(ir::Function& function) {
  ir::Dominators dominators(function);
  ir::Loops loops(function, dominators);
  MemoryKinds memory(function);
  Replacements replacements(function);
  std::vector<std::pair<Round, std::vector<Round::Known>>> rounds;
  for (const auto& loop : loops.all()) {
    const std::vector<Block*>& preds = loop->header->preds;
    if (preds.size() != 2) continue;
    size_t back = loops.contains(loop.get(), preds[0]) ? 0 : 1;
    std::vector<Block*> blocks;
    size_t size = 0;
    for (const auto& block : function.blocks) {
      if (loops.of(block.get()) != loop.get()) continue;
      blocks.push_back(block.get());
      size += block->instrs.size();
    }
    bool isInnermost = blocks.size() == loop->blocks.size();
    if (!isInnermost || size > kLargestLoop) continue;
    Round round(function, blocks, preds[1 - back], preds[back], dominators, memory);
    std::vector<Round::Known> found = round.find();
    if (!found.empty()) rounds.emplace_back(std::move(round), std::move(found));
  }
  if (rounds.empty()) return;
  for (auto& [round, found] : rounds) round.carry(found, replacements);
  replacements.apply();
  function.removeUnreachable();  // puts the new blocks into order
}

}  // namespace loonie::opt
