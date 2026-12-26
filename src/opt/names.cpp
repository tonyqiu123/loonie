#include "opt/names.h"

#include <algorithm>

#include "runtime/abi.h"

namespace loonie::opt {

using ir::Instr;
using ir::Op;

bool isNewArray(const Instr& instr) {
  if (instr.op == Op::NewArray) return true;
  if (instr.op != Op::Runtime) return false;
  auto fn = static_cast<runtime::Fn>(instr.imm);
  return fn == runtime::Fn::FilledArray || fn == runtime::Fn::SliceArray;
}

bool Names::isBefore(const Instr& a, const Instr& b) const {
  if (a.block != b.block) return dominators_.dominates(a.block, b.block);
  const std::vector<Instr*>& instrs = a.block->instrs;
  return std::ranges::find(instrs, &a) < std::ranges::find(instrs, &b);
}

bool Names::areDifferent(const Instr* a, const Instr* b, Pairs& assumed) const {
  if (a == b) return false;
  auto isNew = [](const Instr& instr) { return instr.has(ir::kAlloc) || isNewArray(instr); };
  // What was there before cannot be the new object.
  if (isNew(*a) && (isNew(*b) || isBefore(*b, *a))) return true;
  if (isNew(*b) && isBefore(*a, *b)) return true;

  // Two arrays that change places in every round are phis of each other. They start as different
  // objects, and if they are different in one round, they are in the next. So that is assumed.
  if (a->op != Op::Phi) std::swap(a, b);
  if (a->op != Op::Phi) return false;
  bool bothChoose = b->op == Op::Phi && b->block == a->block;
  // Otherwise `b` has to keep its value while `a` gets a new one.
  bool isOlder = b->block != a->block && dominators_.dominates(b->block, a->block);
  if (!bothChoose && !isOlder) return false;
  if (!assumed.insert({std::min(a, b), std::max(a, b)}).second) return true;
  for (size_t i = 0; i < a->args.size(); ++i) {
    if (!areDifferent(a->args[i], bothChoose ? b->args[i] : b, assumed)) return false;
  }
  return true;
}

}  // namespace loonie::opt
