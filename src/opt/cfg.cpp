#include "opt/cfg.h"

#include <algorithm>

#include "ir/dominators.h"
#include "ir/loops.h"
#include "opt/rewrite.h"

namespace loonie::opt {
namespace {

using ir::Block;
using ir::Instr;
using ir::Op;

bool hasPhis(const Block* block) { return block->instrs.front()->op == Op::Phi; }

bool simplifyBranch(Block* block) {
  Instr* branch = block->terminator();
  if (branch->op != Op::Branch) return false;
  Instr* condition = branch->args[0];
  if (condition->isConst()) {
    branchToJump(block, condition->imm ? 0 : 1);
    return true;
  }
  if (condition->op == Op::Not) {
    branch->args[0] = condition->args[0];
    std::swap(block->succs[0], block->succs[1]);
    return true;
  }
  if (block->succs[0] == block->succs[1] && !hasPhis(block->succs[0])) {
    branchToJump(block, 0);
    return true;
  }
  return false;
}

// Appends the only successor of `block` if `block` is its only predecessor.
bool joinWithSuccessor(Block* block, const Block* entry) {
  if (block->succs.size() != 1) return false;
  Block* next = block->succs[0];
  if (next->preds.size() != 1 || next == block || next == entry) return false;
  block->instrs.pop_back();
  for (Instr* instr : next->instrs) {
    instr->block = block;
    block->instrs.push_back(instr);
  }
  block->succs = std::move(next->succs);
  for (Block* succ : block->succs) std::ranges::replace(succ->preds, next, block);
  next->instrs.clear();
  next->preds.clear();
  next->succs.clear();
  return true;
}

// Sends the predecessors of a block that only jumps on straight to its target.
bool skipEmptyBlock(Block* block, const Block* entry) {
  if (block == entry || block->instrs.size() != 1 || block->terminator()->op != Op::Jump) {
    return false;
  }
  Block* target = block->succs[0];
  if (target == block) return false;
  bool changed = false;
  for (Block* pred : std::vector(block->preds)) {
    // Two edges from the same block could need two different values in one phi.
    if (hasPhis(target) && std::ranges::count(target->preds, pred)) continue;
    auto edge = std::ranges::find(target->preds, block) - target->preds.begin();
    redirect(pred, block, target, [&](const Instr* phi) { return phi->args[edge]; });
    changed = true;
  }
  return changed;
}

}  // namespace

void simplifyCfg(ir::Function& function) {
  bool changed = true;
  while (changed) {
    changed = false;
    for (auto& block : function.blocks) changed |= simplifyBranch(block.get());
    function.removeUnreachable();

    // With one predecessor there is nothing to choose from.
    Replacements replacements(function);
    for (auto& block : function.blocks) {
      if (block->preds.size() != 1) continue;
      for (Instr* phi : block->instrs) {
        if (phi->op != Op::Phi) break;
        replacements.replace(phi, phi->args[0]);
      }
    }
    replacements.apply();

    for (auto& block : function.blocks) {
      if (block->instrs.empty()) continue;  // joined with another one already
      while (joinWithSuccessor(block.get(), function.entry())) changed = true;
      changed |= skipEmptyBlock(block.get(), function.entry());
    }
    function.removeUnreachable();
  }
}

void addPreheaders(ir::Function& function) {
  ir::Dominators dominators(function);
  ir::Loops loops(function, dominators);
  for (const auto& loop : loops.all()) {
    Block* header = loop->header;
    std::vector<Block*> outside;
    for (Block* pred : header->preds) {
      if (!loops.contains(loop.get(), pred)) outside.push_back(pred);
    }
    if (outside.size() == 1 && outside[0]->succs.size() == 1) continue;

    Block* preheader = function.addBlock();
    std::vector<Instr*> merged;  // one for each phi of the header
    for (Instr* phi : header->instrs) {
      if (phi->op != Op::Phi) break;
      merged.push_back(function.append(preheader, Op::Phi, phi->ty));
    }
    for (Block* pred : outside) {
      auto edge = std::ranges::find(header->preds, pred) - header->preds.begin();
      std::vector<Instr*> values;
      for (size_t i = 0; i < merged.size(); ++i) values.push_back(header->instrs[i]->args[edge]);
      size_t next = 0;
      redirect(pred, header, preheader, [&](const Instr*) { return values[next++]; });
    }
    function.append(preheader, Op::Jump, ir::Ty::Void);
    connect(preheader, header);
    for (size_t i = 0; i < merged.size(); ++i) header->instrs[i]->args.push_back(merged[i]);
  }
  function.removeUnreachable();
}

}  // namespace loonie::opt
