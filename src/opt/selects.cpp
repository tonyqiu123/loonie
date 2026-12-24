#include "opt/selects.h"

#include <algorithm>
#include <unordered_set>
#include <utility>

#include "ir/loops.h"

namespace loonie::opt {
namespace {

using ir::Block;
using ir::Instr;
using ir::Op;

// With more than this, a branch that the processor guesses right would be cheaper.
constexpr int kMostWork = 2;  // instructions, on both ways together
constexpr int kMostSelects = 2;

// Takes one cycle, and does no harm if the program would not have run it.
bool isCheap(const Instr& instr) {
  switch (instr.op) {
    case Op::Const:
    case Op::Add:
    case Op::Sub:
    case Op::And:
    case Op::Or:
    case Op::Xor:
    case Op::Neg:
    case Op::Not:
    case Op::Lt:
    case Op::Le:
    case Op::Eq: return true;
    case Op::Shl:
    case Op::Sar:
    case Op::Shr: return instr.args[1]->isConst();
    default: return false;
  }
}

// Whether `block` lies between `from` and one other block, and does only cheap work.
bool isDetour(const Block& block, const Block& from) {
  if (block.preds.size() != 1 || block.preds[0] != &from || block.succs.size() != 1) return false;
  return std::all_of(block.instrs.begin(), block.instrs.end() - 1,
                     [](const Instr* instr) { return isCheap(*instr); });
}

int workOf(const Block& block) {
  return static_cast<int>(std::ranges::count_if(block.instrs, [](const Instr* instr) {
    return !instr->isConst() && !instr->has(ir::kTerminator);
  }));
}

// A branch whose ways meet in `after`. Each way is a detour, or leads there directly.
struct Choice {
  Block* after = nullptr;
  Block* detours[2] = {};  // if the condition is true, and if it is false; or null
};

Choice findChoice(const Block& block) {
  if (block.terminator()->op != Op::Branch) return {};
  Block* ways[2] = {block.succs[0], block.succs[1]};
  bool isLong[2] = {isDetour(*ways[0], block), isDetour(*ways[1], block)};
  Choice choice;
  for (int way : {0, 1}) {
    if (!isLong[way]) continue;
    Block* end = ways[way]->succs[0];
    if (end == ways[1 - way]) {
      choice.detours[way] = ways[way];
    } else if (isLong[1 - way] && end == ways[1 - way]->succs[0]) {
      choice.detours[0] = ways[0];
      choice.detours[1] = ways[1];
    } else {
      continue;
    }
    choice.after = end;
    break;
  }
  if (choice.after == &block) return {};
  return choice;
}

using Values = std::unordered_set<const Instr*>;

// The phis whose value goes into the next round of a loop around them.
Values findCarried(const ir::Function& function) {
  Values carried;
  ir::Dominators dominators(function);
  ir::Loops loops(function, dominators);
  for (const auto& loop : loops.all()) {
    std::vector<const Instr*> left;
    for (const Instr* phi : loop->header->instrs) {
      if (phi->op == Op::Phi) left.push_back(phi);
    }
    while (!left.empty()) {
      const Instr* phi = left.back();
      left.pop_back();
      for (const Instr* arg : phi->args) {
        bool isInside = arg->op == Op::Phi && loops.contains(loop.get(), arg->block);
        if (isInside && carried.insert(arg).second) left.push_back(arg);
      }
    }
  }
  return carried;
}

// "The largest so far" and "back to the start at the end": tests of the value that they
// then change, round after round. Nearly all of them go the same way. With a select, every
// round would have to wait for the comparison in the one before.
bool isRarelyTaken(const Instr& condition, const Instr& phi, const Instr* yes, const Instr* no,
                   const Values& carried) {
  return carried.contains(&phi) &&
         std::ranges::any_of(condition.args, [&](const Instr* compared) {
           return !compared->isConst() && (compared == yes || compared == no);
         });
}

bool convert(ir::Function& function, Block& block, const Values& carried) {
  Choice choice = findChoice(block);
  if (!choice.after) return false;
  std::vector<Block*>& preds = choice.after->preds;
  // The operands that the phis have for the two ways.
  size_t edges[2];
  int work = 0;
  for (int way : {0, 1}) {
    const Block* from = choice.detours[way] ? choice.detours[way] : &block;
    edges[way] = std::ranges::find(preds, from) - preds.begin();
    if (choice.detours[way]) work += workOf(*choice.detours[way]);
  }
  Instr* branch = block.instrs.back();
  Instr* condition = branch->args[0];
  bool isOpposite = false;
  for (; condition->op == Op::Not; condition = condition->args[0]) isOpposite = !isOpposite;
  std::vector<Instr*> phis;
  int selects = 0;
  for (Instr* instr : choice.after->instrs) {
    if (instr->op != Op::Phi) break;
    phis.push_back(instr);
    const Instr *yes = instr->args[edges[0]], *no = instr->args[edges[1]];
    if (yes == no) continue;
    ++selects;
    if (isRarelyTaken(*condition, *instr, yes, no, carried)) return false;
  }
  if (work > kMostWork || selects > kMostSelects) return false;

  block.instrs.pop_back();
  for (Block* detour : choice.detours) {
    if (!detour) continue;
    detour->instrs.pop_back();
    for (Instr* instr : detour->instrs) {
      instr->block = &block;
      block.instrs.push_back(instr);
    }
    // Nothing leads there any more.
    detour->instrs.clear();
    detour->preds.clear();
    detour->succs.clear();
  }
  for (Instr* phi : phis) {
    Instr* values[2] = {phi->args[edges[0]], phi->args[edges[1]]};
    if (values[0] != values[1]) {
      if (isOpposite) std::swap(values[0], values[1]);
      phi->args[edges[0]] = function.append(&block, Op::Select, phi->ty,
                                            {condition, values[0], values[1]}, 0, branch->loc);
    }
    phi->args.erase(phi->args.begin() + edges[1]);
  }
  function.append(&block, Op::Jump, ir::Ty::Void, {}, 0, branch->loc);
  preds[edges[0]] = &block;
  preds.erase(preds.begin() + edges[1]);
  block.succs = {choice.after};
  return true;
}

}  // namespace

void convertBranches(ir::Function& function) {
  Values carried = findCarried(function);
  bool changed = false;
  for (const auto& block : function.blocks) {
    if (!block->instrs.empty()) changed |= convert(function, *block, carried);
  }
  if (changed) function.removeUnreachable();
}

}  // namespace loonie::opt
