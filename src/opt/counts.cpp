#include "opt/counts.h"

#include <algorithm>
#include <optional>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "ir/dominators.h"
#include "ir/loops.h"
#include "opt/cfg.h"
#include "opt/fast_loop.h"
#include "types.h"

namespace loonie::opt {
namespace {

using ir::Block;
using ir::Instr;
using ir::Op;
using ir::Ty;

constexpr int64_t kRounds = 16;   // of the old loop, for one of the fast loop
constexpr size_t kMostBlocks = 12;

// A string, or an array of chars or bools.
bool isByteLoad(const Instr& instr) {
  return instr.op == Op::StringByte ||
         (instr.op == Op::ItemGet && instr.type->itemKind() == ItemKind::Byte);
}

// A loop without effects that only counts, and what the fast version of it needs to know.
class Candidate {
 public:
  Candidate(const CountedLoop& loop, std::vector<Block*> blocks)
      : loop(loop), blocks(std::move(blocks)), inside_(this->blocks.begin(), this->blocks.end()) {
    this->loop.blocks = this->blocks;
  }

  bool fits(const ir::Dominators& dominators, Facts& facts) {
    if (!isSteady(loop.end)) return false;
    for (Block* block : blocks) {
      // Every round gets there.
      if (dominators.dominates(block, loop.last)) always.insert(block);
      for (const Block* succ : block->succs) {
        if (!inside_.contains(succ) && block != loop.last) return false;
      }
      for (Instr* instr : block->instrs) {
        if (!classify(instr)) return false;
      }
    }
    // Whatever goes around the loop has to be one of its counters.
    for (Instr* counter : counters) {
      size_t back = loop.header->preds[0] == loop.last ? 0 : 1;
      if (!isCount(counter->args[back], counter)) return false;
    }
    if (counters.empty()) return false;
    loop.learnLimits(facts);
    std::erase_if(needRange, [&](const Instr* value) {
      return facts.lowest(value, loop.entry()) >= 0 && facts.highest(value, loop.entry()) <= 255;
    });
    return true;
  }

  std::optional<int64_t> offsetOf(const Instr* instr) const {
    auto found = offsets_.find(instr);
    return found == offsets_.end() ? std::nullopt : std::optional(found->second);
  }
  bool isSteady(const Instr* instr) const {
    return instr->isConst() || !inside_.contains(instr->block);
  }

  CountedLoop loop;
  std::vector<Block*> blocks;  // each one behind those that lead to it
  std::unordered_set<const Block*> always;
  std::vector<Instr*> counters;      // phis of the header
  std::vector<IndexCheck> checks;
  std::vector<Instr*> needRange;     // only right in the fast loop if they fit into a byte

 private:
  bool classify(Instr* instr) {
    if (instr == loop.counter) {
      offsets_[instr] = 0;
      return true;
    }
    if (instr->isConst() || instr == loop.last->terminator()->args[0]) return true;
    if (auto offset = offsetFromCounter(*instr, offsets_)) {
      offsets_[instr] = *offset;
      return true;
    }
    switch (instr->op) {
      case Op::Phi:
        if (instr->block == loop.header) {
          counters.push_back(instr);
          return instr->ty == Ty::I64;
        }
        if (instr->ty == Ty::I64) return true;  // see isCount()
        return areMasks(instr->args) && addMask(instr);
      case Op::CheckIndex: {
        auto offset = offsetOf(instr->args[0]);
        if (!offset || !isSteady(instr->args[1])) return false;
        offsets_[instr] = *offset;
        checks.push_back({instr->args[1], *offset});
        return true;
      }
      case Op::StringByte:
      case Op::ItemGet:
        if (!isByteLoad(*instr) || !offsetOf(instr->args[2])) return false;
        if (!isSteady(instr->args[0]) || !isSteady(instr->args[1])) return false;
        // If only some rounds read this byte, it may be out of range for the others.
        if (!always.contains(instr->block) && instr->args[2]->op != Op::CheckIndex) return false;
        return instr->ty != Ty::Bool || addMask(instr);
      case Op::Eq:
      case Op::Lt:
      case Op::Le: {
        bool isSame = isSteady(instr->args[0]) && isSteady(instr->args[1]);
        return !isSame && isByte(instr->args[0]) && isByte(instr->args[1]) && addMask(instr);
      }
      case Op::Not: return areMasks(instr->args) && addMask(instr);
      case Op::Select:
        if (instr->ty == Ty::I64) return true;  // see isCount()
        return areMasks(instr->args) && addMask(instr);
      case Op::Add: return true;  // see isCount()
      case Op::Jump: return true;
      case Op::Branch: return instr == loop.last->terminator() || isMask(instr->args[0]);
      default: return false;
    }
  }

  // Whether `value` is a bool that sixteen rounds can have as a mask.
  bool isMask(const Instr* value) const {
    return value->ty == Ty::Bool && (value->isConst() || masks_.contains(value));
  }
  bool areMasks(const std::vector<Instr*>& values) const {
    return std::ranges::all_of(values, [&](const Instr* value) { return isMask(value); });
  }
  bool addMask(const Instr* value) { return masks_.insert(value).second; }

  bool isByte(Instr* value) {
    if (value->ty != Ty::I64) return false;
    if (value->isConst()) return 0 <= value->imm && value->imm <= 255;
    if (!isSteady(value)) return isByteLoad(*value);
    if (!std::ranges::count(needRange, value)) needRange.push_back(value);
    return true;
  }

  // Whether `value` is always `counter` or `counter` + 1. The counts are looked at from the end of
  // the loop, where it is known which counter each of them belongs to.
  bool isCount(const Instr* value, const Instr* counter, bool canGrow = true) {
    if (value == counter) return true;
    if (value->isConst() || isSteady(value)) return false;
    if (value->op == Op::Add) {
      return canGrow && value->args[1]->isConst() && value->args[1]->imm == 1 &&
             isCount(value->args[0], counter, false);
    }
    if (value->op == Op::Select) {
      return isMask(value->args[0]) && isCount(value->args[1], counter, canGrow) &&
             isCount(value->args[2], counter, canGrow);
    }
    return value->op == Op::Phi && value->block != loop.header &&
           std::ranges::all_of(value->args, [&](const Instr* arg) {
             return isCount(arg, counter, canGrow);
           });
  }

  std::unordered_set<const Block*> inside_;
  std::unordered_map<const Instr*, int64_t> offsets_;
  std::unordered_set<const Instr*> masks_;
};

// Sixteen rounds, each of which is in or not. If all or none are, there is no need for a register.
struct Mask {
  enum Kind { None, All, Some } kind;
  Instr* bytes = nullptr;
};

class Writer {
 public:
  Writer(ir::Function& function, const Candidate& old)
      : old_(old), fast_(function, old.loop, kRounds, old.counters) {}

  void run() {
    for (Instr* value : old_.needRange) {
      Instr* zero = fast_.number(0);
      Instr* most = fast_.number(255);
      fast_.require(fast_.prepare(Op::Le, Ty::Bool, {zero, value}, *value));
      fast_.require(fast_.prepare(Op::Le, Ty::Bool, {value, most}, *value));
    }
    fast_.begin(old_.checks);
    size_t back = old_.loop.header->preds[0] == old_.loop.last ? 0 : 1;
    std::vector<Instr*> carried, next;
    for (size_t i = 0; i < old_.counters.size(); ++i) {
      carried.push_back(fast_.carry(fast_.start(i)));
    }
    for (size_t i = 0; i < old_.counters.size(); ++i) {
      const Instr& counter = *old_.counters[i];
      Mask grown = growth(counter.args[back], &counter);
      Instr* more = grown.kind == Mask::Some ? emit(Op::BytesCount, Ty::I64, {grown.bytes})
                                             : fast_.number(grown.kind == Mask::All ? kRounds : 0);
      next.push_back(fast_.emit(fast_.body(), Op::Add, Ty::I64, {carried[i], more}, counter));
      FastLoop::setNext(carried[i], next[i]);
    }
    fast_.end(next);
  }

 private:
  // The place in the source is that of the loop: no instruction belongs to one round.
  Instr* emit(Op op, Ty ty, std::vector<Instr*> args) {
    return fast_.emit(fast_.body(), op, ty, std::move(args), *old_.loop.counter);
  }

  Mask both(Mask a, Mask b) {
    if (a.kind == Mask::None || b.kind == Mask::All) return a;
    if (b.kind == Mask::None || a.kind == Mask::All) return b;
    return {Mask::Some, emit(Op::BytesAnd, Ty::Bytes, {a.bytes, b.bytes})};
  }
  Mask either(Mask a, Mask b) {
    if (a.kind == Mask::All || b.kind == Mask::None) return a;
    if (b.kind == Mask::All || a.kind == Mask::None) return b;
    return {Mask::Some, emit(Op::BytesOr, Ty::Bytes, {a.bytes, b.bytes})};
  }
  Mask opposite(Mask a) {
    if (a.kind == Mask::Some) return {Mask::Some, emit(Op::BytesNot, Ty::Bytes, {a.bytes})};
    return {a.kind == Mask::All ? Mask::None : Mask::All};
  }

  // The rounds in which control gets to a block.
  Mask roundsAt(const Block* block) {
    if (old_.always.contains(block)) return {Mask::All};
    if (auto found = blocks_.find(block); found != blocks_.end()) return found->second;
    Mask rounds{Mask::None};
    for (size_t i = 0; i < block->preds.size(); ++i) {
      rounds = either(rounds, roundsOnEdge(block->preds[i], block));
    }
    return blocks_[block] = rounds;
  }

  Mask roundsOnEdge(const Block* from, const Block* to) {
    Mask rounds = roundsAt(from);
    if (from->succs.size() < 2 || from->succs[0] == from->succs[1]) return rounds;
    Mask condition = maskOf(from->terminator()->args[0]);
    return both(rounds, from->succs[0] == to ? condition : opposite(condition));
  }

  // The rounds in which a bool is true. Where control does not get to it, it can be anything.
  Mask maskOf(const Instr* value) {
    if (value->isConst()) return {value->imm ? Mask::All : Mask::None};
    if (auto found = masks_.find(value); found != masks_.end()) return found->second;
    Mask mask{Mask::Some};
    switch (value->op) {
      case Op::Eq: mask.bytes = compare(Op::BytesEq, value->args[0], value->args[1]); break;
      case Op::Le: mask.bytes = compare(Op::BytesLe, value->args[0], value->args[1]); break;
      case Op::Lt:  // a < b is not b <= a
        mask = opposite({Mask::Some, compare(Op::BytesLe, value->args[1], value->args[0])});
        break;
      case Op::ItemGet: {
        Instr* yes = same(fast_.number(1));
        mask.bytes = emit(Op::BytesEq, Ty::Bytes, {load(value), yes});
        break;
      }
      case Op::Not: mask = opposite(maskOf(value->args[0])); break;
      case Op::Select: mask = choose(value, [&](const Instr* arg) { return maskOf(arg); }); break;
      default: mask = merge(value, [&](const Instr* arg) { return maskOf(arg); }); break;
    }
    return masks_[value] = mask;
  }

  // The rounds in which the value is one more than the counter.
  Mask growth(const Instr* value, const Instr* counter) {
    if (value == counter) return {Mask::None};
    if (value->op == Op::Add) return {Mask::All};
    auto next = [&](const Instr* arg) { return growth(arg, counter); };
    return value->op == Op::Select ? choose(value, next) : merge(value, next);
  }

  template <typename F>
  Mask choose(const Instr* select, F maskFor) {
    Mask condition = maskOf(select->args[0]);
    Mask yes = both(condition, maskFor(select->args[1]));
    return either(yes, both(opposite(condition), maskFor(select->args[2])));
  }

  template <typename F>
  Mask merge(const Instr* phi, F maskFor) {
    Mask merged{Mask::None};
    for (size_t i = 0; i < phi->args.size(); ++i) {
      Mask value = maskFor(phi->args[i]);
      if (value.kind == Mask::None) continue;
      merged = either(merged, both(roundsOnEdge(phi->block->preds[i], phi->block), value));
    }
    return merged;
  }

  Instr* compare(Op op, Instr* a, Instr* b) {
    Instr* left = bytesOf(a);
    return emit(op, Ty::Bytes, {left, bytesOf(b)});
  }

  Instr* bytesOf(Instr* value) { return old_.isSteady(value) ? same(value) : load(value); }

  Instr* load(const Instr* value) {
    Instr*& found = loads_[value];
    if (found) return found;
    Instr* index = fast_.counter();
    if (int64_t offset = *old_.offsetOf(value->args[2])) {
      index = emit(Op::Add, Ty::I64, {index, fast_.number(offset)});
    }
    return found = emit(Op::BytesGet, Ty::Bytes, {value->args[0], value->args[1], index});
  }

  // The same byte sixteen times, made in front of the loop.
  Instr* same(Instr* value) {
    if (value->isConst()) {
      Instr*& found = constants_[value->imm];
      if (!found) found = spread(fast_.number(value->imm));
      return found;
    }
    Instr*& found = loads_[value];
    if (!found) found = spread(value);
    return found;
  }
  Instr* spread(Instr* value) {
    return fast_.emit(fast_.front(), Op::BytesOf, Ty::Bytes, {value}, *old_.loop.counter);
  }

  const Candidate& old_;
  FastLoop fast_;
  std::unordered_map<const Block*, Mask> blocks_;
  std::unordered_map<const Instr*, Mask> masks_;
  std::unordered_map<const Instr*, Instr*> loads_;    // also of what is the same in every round
  std::unordered_map<int64_t, Instr*> constants_;
};

}  // namespace

void countBytes(ir::Function& function) {
  function.removeUnreachable();  // also puts the blocks in reverse postorder
  ir::Dominators dominators(function);
  bool hasNewPhis = addPhisBehindLoops(function, dominators);
  ir::Loops loops(function, dominators);
  Facts facts(function);
  std::vector<Candidate> found;
  for (const auto& loop : loops.all()) {
    if (loop->blocks.size() > kMostBlocks) continue;
    std::vector<Block*> inOrder;
    for (const auto& block : function.blocks) {
      if (loops.of(block.get()) == loop.get()) inOrder.push_back(block.get());
    }
    if (inOrder.size() != loop->blocks.size()) continue;  // there is another loop inside
    auto counted = CountedLoop::find(loop->header, inOrder.back());
    if (!counted) continue;
    Candidate candidate(*counted, std::move(inOrder));
    if (candidate.fits(dominators, facts)) found.push_back(std::move(candidate));
  }
  for (const Candidate& loop : found) Writer(function, loop).run();
  // Some of the conditions may be known to fail.
  if (hasNewPhis || !found.empty()) simplifyCfg(function);
}

}  // namespace loonie::opt
