#include "opt/checks.h"

#include "opt/facts.h"
#include "opt/rewrite.h"
#include "runtime/abi.h"

namespace loonie::opt {
namespace {

using ir::Instr;
using ir::Op;

bool cannotFail(const Instr& check, Facts& facts) {
  Facts::Point at = facts.before(&check);
  switch (check.op) {
    case Op::CheckIndex:
      return facts.lowest(check.args[0], at) >= 0 && facts.isLess(check.args[0], check.args[1], at);
    case Op::CheckNonZero:
    case Op::CheckNotEmpty:
      return facts.lowest(check.args[0], at) > 0 || facts.highest(check.args[0], at) < 0;
    case Op::CheckChar:
      return facts.lowest(check.args[0], at) >= 0 && facts.highest(check.args[0], at) <= 255;
    default: return false;
  }
}

}  // namespace

void removeChecks(ir::Function& function) {
  Facts facts(function);
  Replacements replacements(function);
  for (const auto& block : function.blocks) {
    for (Instr* instr : block->instrs) {
      if (cannotFail(*instr, facts)) replacements.replace(instr, instr->args[0]);
    }
  }
  replacements.apply();
}

// Whether the result is the first operand, and only there to keep things in order.
static bool returnsOperand(const Instr& instr) {
  if (instr.args.empty()) return false;
  if (instr.op == Op::Runtime) return static_cast<runtime::Fn>(instr.imm) == runtime::Fn::StringFill;
  return instr.has(ir::kGuard) || instr.op == Op::Payload || instr.op == Op::StringPut;
}

void bypassChecks(ir::Function& function) {
  auto operandOf = [](Instr* instr) {
    while (returnsOperand(*instr)) instr = instr->args[0];
    return instr;
  };
  for (const auto& block : function.blocks) {
    for (Instr* instr : block->instrs) {
      for (Instr*& arg : instr->args) arg = operandOf(arg);
    }
  }
}

}  // namespace loonie::opt
