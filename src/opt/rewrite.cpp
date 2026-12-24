#include "opt/rewrite.h"

namespace loonie::opt {

using ir::Instr;

void Replacements::replace(Instr* from, Instr* to) {
  if (from->id >= static_cast<int>(to_.size())) to_.resize(function_.instrCount());
  to_[from->id] = to;
}

Instr* Replacements::find(Instr* instr) {
  Instr* last = instr;
  while (last->id < static_cast<int>(to_.size()) && to_[last->id]) last = to_[last->id];
  // Shorten the chain, so that long ones are walked only once.
  while (instr != last) {
    Instr* next = to_[instr->id];
    to_[instr->id] = last;
    instr = next;
  }
  return last;
}

void Replacements::apply() {
  if (empty()) return;
  for (auto& block : function_.blocks) {
    std::erase_if(block->instrs, [&](Instr* instr) {
      return instr->id < static_cast<int>(to_.size()) && to_[instr->id];
    });
    for (Instr* instr : block->instrs) {
      for (Instr*& arg : instr->args) arg = find(arg);
    }
  }
}

}  // namespace loonie::opt
