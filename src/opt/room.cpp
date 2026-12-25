#include "opt/room.h"

#include <algorithm>
#include <optional>

#include "ir/dominators.h"
#include "ir/loops.h"
#include "opt/fast_loop.h"
#include "runtime/abi.h"

namespace loonie::opt {
namespace {

using ir::Block;
using ir::Instr;
using ir::Op;
using ir::Ty;

bool makesRoom(const Instr* instr) {
  return instr->op == Op::Runtime &&
         static_cast<runtime::Fn>(instr->imm) == runtime::Fn::GrowArray;
}

std::optional<CountedLoop> findCounted(const ir::Loops& loops, const ir::Loop& loop) {
  for (Block* last : loop.header->preds) {
    if (!loops.contains(&loop, last)) continue;
    if (auto counted = CountedLoop::find(loop.header, last)) return counted;
  }
  return std::nullopt;
}

}  // namespace

void expectPushes(ir::Function& function) {
  ir::Dominators dominators(function);
  ir::Loops loops(function, dominators);
  for (const auto& loop : loops.all()) {
    auto counted = findCounted(loops, *loop);
    if (!counted) continue;
    Instr* end = counted->end;
    if (!end->isConst() && loops.contains(loop.get(), end->block)) continue;
    for (Block* block : loop->blocks) {
      auto call = std::ranges::find_if(block->instrs, makesRoom);
      if (call == block->instrs.end() || loops.of(block) != loop.get()) continue;
      // The block in front of it has the push, or at least the test whether there is room.
      if (block->preds.size() != 1 || !dominators.dominates(block->preds[0], counted->last)) {
        continue;
      }
      auto insert = [&](Op op, std::vector<Instr*> args, int64_t imm) {
        Instr* instr = function.create(op, Ty::I64, std::move(args), imm, (*call)->loc);
        instr->inlinedAt = (*call)->inlinedAt;
        instr->block = block;
        call = block->instrs.insert(call, instr) + 1;
        return instr;
      };
      if (end->isConst()) end = insert(Op::Const, {}, end->imm);
      (*call)->args[1] = insert(Op::Sub, {end, counted->counter}, 0);
    }
  }
}

}  // namespace loonie::opt
