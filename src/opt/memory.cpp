#include "opt/memory.h"

#include "runtime/abi.h"

namespace loonie::opt {

using ir::Op;

bool MemoryKinds::keyOf(const ir::Instr& instr, Key& key) {
  switch (instr.op) {
    case Op::FieldGet:
    case Op::FieldSet: key = {Op::FieldGet, instr.type, instr.imm}; return true;
    case Op::CellGet:
    case Op::CellSet: key = {Op::CellGet, instr.type, 0}; return true;
    case Op::ItemGet:
    case Op::ItemSet: key = {Op::ItemGet, instr.type, 0}; return true;
    case Op::ArrayLen:
    case Op::ArraySetLen: key = {Op::ArrayLen, nullptr, 0}; return true;
    case Op::ArrayCapacity: key = {Op::ArrayCapacity, nullptr, 0}; return true;
    case Op::ArrayData: key = {Op::ArrayData, nullptr, 0}; return true;
    case Op::GlobalGet:
    case Op::GlobalSet:
    case Op::GlobalInit: key = {Op::GlobalGet, nullptr, instr.imm}; return true;
    default: return false;
  }
}

MemoryKinds::MemoryKinds(const ir::Function& function) {
  Key key;
  for (const auto& block : function.blocks) {
    for (const ir::Instr* instr : block->instrs) {
      if (keyOf(*instr, key)) kinds_.try_emplace(key, count());
    }
  }
}

int MemoryKinds::of(const ir::Instr& instr) const {
  Key key;
  if (!keyOf(instr, key)) return -1;
  auto found = kinds_.find(key);
  return found == kinds_.end() ? -1 : found->second;
}

bool MemoryKinds::mayWrite(const ir::Instr& instr, int kind) const {
  if (instr.op == Op::Runtime) {
    // Only this one changes anything that compiled code can see.
    if (static_cast<runtime::Fn>(instr.imm) != runtime::Fn::GrowArray) return false;
    for (Op op : {Op::ArrayCapacity, Op::ArrayData}) {
      auto found = kinds_.find({op, nullptr, 0});
      if (found != kinds_.end() && found->second == kind) return true;
    }
    return false;
  }
  if (instr.has(ir::kCall)) return true;
  return instr.has(ir::kWrite) && of(instr) == kind;
}

}  // namespace loonie::opt
