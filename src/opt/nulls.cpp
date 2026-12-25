#include "opt/nulls.h"

#include <algorithm>

namespace loonie::opt {
namespace {

using ir::Block;
using ir::Instr;
using ir::Op;

// Whether it reads or changes the object that is its first operand.
bool needsObject(const Instr& instr) {
  switch (instr.op) {
    case Op::FieldGet:
    case Op::FieldSet:
    case Op::StringLen:
    case Op::StringData:
    case Op::StringByte:
    case Op::ArrayLen:
    case Op::ArrayCapacity:
    case Op::ArrayData:
    case Op::ArraySetLen:
    case Op::ItemGet:
    case Op::ItemSet: return true;
    default: return false;
  }
}

}  // namespace

Nulls::Nulls(const ir::Function& function, const ir::Dominators& dominators)
    : dominators_(dominators) {
  bool changed = true;
  while (changed) {
    changed = false;
    for (const auto& block : function.blocks) {
      for (const Instr* instr : block->instrs) {
        if (instr->ty != ir::Ty::Ref || readers_.contains(instr)) continue;
        bool merges = instr->op == Op::Phi || instr->op == Op::Select;
        bool isNull = instr->isConst() ||
                      (merges && std::ranges::any_of(instr->args, [&](const Instr* arg) {
                         return readers_.contains(arg);
                       }));
        if (isNull) changed = readers_.try_emplace(instr).second;
      }
    }
  }
  for (const auto& block : function.blocks) {
    for (const Instr* instr : block->instrs) {
      if (!needsObject(*instr)) continue;
      auto found = readers_.find(instr->args[0]);
      if (found != readers_.end()) found->second.push_back(instr);
    }
  }
}

bool Nulls::canBeNull(const Instr* object, const Block* block) const {
  auto found = readers_.find(object);
  return found != readers_.end() &&
         std::ranges::none_of(found->second, [&](const Instr* reader) {
           return dominators_.dominates(reader->block, block);
         });
}

}  // namespace loonie::opt
