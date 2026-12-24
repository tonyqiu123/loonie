#include "opt/dce.h"

#include "runtime/abi.h"

namespace loonie::opt {
namespace {

using ir::Instr;
using ir::Op;

bool hasEffect(const Instr& instr) {
  if (instr.op == Op::Runtime) {
    return runtime::info(static_cast<runtime::Fn>(instr.imm)).hasEffect();
  }
  return instr.has(ir::kGuard | ir::kWrite | ir::kCall | ir::kTerminator);
}

}  // namespace

void removeDeadInstructions(ir::Function& function) {
  // Start from what must stay and follow the operands. Counting uses would miss
  // phis in a loop that only use each other.
  std::vector<bool> needed(function.instrCount());
  std::vector<const Instr*> work;
  auto need = [&](const Instr* instr) {
    if (needed[instr->id]) return;
    needed[instr->id] = true;
    work.push_back(instr);
  };
  for (const auto& block : function.blocks) {
    for (const Instr* instr : block->instrs) {
      if (hasEffect(*instr)) need(instr);
    }
  }
  while (!work.empty()) {
    const Instr* instr = work.back();
    work.pop_back();
    for (const Instr* arg : instr->args) need(arg);
  }
  for (auto& block : function.blocks) {
    std::erase_if(block->instrs, [&](const Instr* instr) { return !needed[instr->id]; });
  }
}

void findUnusedFunctions(ir::Module& module) {
  for (auto& function : module.functions) function->isUsed = false;
  std::vector<ir::Function*> work;
  auto use = [&](size_t index) {
    ir::Function* function = module.functions[index].get();
    if (function->isUsed) return;
    function->isUsed = true;
    work.push_back(function);
  };
  use(module.entry);
  while (!work.empty()) {
    const ir::Function* function = work.back();
    work.pop_back();
    for (const auto& block : function->blocks) {
      for (const Instr* instr : block->instrs) {
        bool isUse = instr->op == Op::Call || instr->op == Op::StaticClosure ||
                     instr->op == Op::NewClosure;
        if (isUse) use(instr->imm);
      }
    }
  }
}

}  // namespace loonie::opt
