#include "opt/early_work.h"

#include <algorithm>
#include <ranges>
#include <unordered_set>
#include <vector>

#include "opt/memory.h"

namespace loonie::opt {
namespace {

using ir::Block;
using ir::Instr;
using ir::Op;
using ir::Ty;

// Every value that moves needs a register until the division is done.
constexpr size_t kMostValues = 8;

bool isSlow(const Instr* instr) { return instr->op == Op::FDiv || instr->op == Op::FSqrt; }

bool isWork(const Instr* instr) {
  switch (instr->op) {
    case Op::FAdd:
    case Op::FSub:
    case Op::FMul:
    case Op::FNeg:
    case Op::AddHalves:
    case Op::PairMax:
    case Op::PairMin:
    case Op::IntToFloat: return true;
    default: return false;
  }
}

// Makes an operand for work, and is only worth moving with it.
bool isOperand(const Instr* instr) {
  return instr->isConst() || instr->op == Op::Pair || instr->op == Op::Half ||
         instr->has(ir::kRead);
}

// Whether a check in front of `load` can be what makes it safe: that an index is in range, although
// this load has no check of its own any more, or that a global has its value. If the index is the
// result of a check, the load waits for that one anyway.
bool needsChecks(const Instr& load) {
  return load.op != Op::ItemGet || load.args[2]->op != Op::CheckIndex;
}

// What can go in front of instruction number `slow` of the block, in the same order.
std::vector<Instr*> findWork(const Block& block, size_t slow, const MemoryKinds& memory) {
  std::unordered_set<const Instr*> waiting = {block.instrs[slow]};
  std::vector<Instr*> ready;
  std::vector<const Instr*> writes;
  bool isBehindCheck = false;
  auto canLoad = [&](const Instr& load) {
    if (isBehindCheck && needsChecks(load)) return false;
    return std::ranges::none_of(writes, [&](const Instr* w) { return memory.mayChange(*w, load); });
  };
  for (Instr* instr : block.instrs | std::views::drop(slow + 1)) {
    if (instr->has(ir::kCall | ir::kAlloc)) break;  // the values would have to survive it
    bool isReady = std::ranges::none_of(instr->args, [&](Instr* a) { return waiting.contains(a); });
    if (instr->has(ir::kRead) && !canLoad(*instr)) isReady = false;
    if ((isWork(instr) || isOperand(instr)) && isReady) {
      ready.push_back(instr);
    } else {
      waiting.insert(instr);
    }
    if (instr->has(ir::kWrite)) writes.push_back(instr);
    if (instr->has(ir::kGuard)) isBehindCheck = true;
  }
  std::vector<Instr*> found;
  std::unordered_set<const Instr*> needed;
  for (Instr* instr : ready | std::views::reverse) {
    if (!isWork(instr) && !needed.contains(instr)) continue;
    needed.insert(instr->args.begin(), instr->args.end());
    found.push_back(instr);
  }
  std::ranges::reverse(found);
  if (found.size() > kMostValues) found.resize(kMostValues);
  return found;
}

}  // namespace

void workBeforeDivisions(ir::Function& function, const PassOptions& options) {
  if (!options.gainsFromEarlyWork) return;
  MemoryKinds memory(function);
  for (const auto& block : function.blocks) {
    std::vector<Instr*>& instrs = block->instrs;
    for (size_t i = 0; i < instrs.size(); ++i) {
      if (!isSlow(instrs[i])) continue;
      std::vector<Instr*> work = findWork(*block, i, memory);
      std::unordered_set<const Instr*> moves(work.begin(), work.end());
      std::erase_if(instrs, [&](const Instr* instr) { return moves.contains(instr); });
      instrs.insert(instrs.begin() + static_cast<ptrdiff_t>(i), work.begin(), work.end());
      i += work.size();
    }
  }
}

}  // namespace loonie::opt
