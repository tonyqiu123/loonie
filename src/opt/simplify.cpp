#include "opt/simplify.h"

#include <algorithm>
#include <bit>
#include <cmath>

#include "opt/evaluate.h"
#include "value.h"

namespace loonie::opt {
namespace {

using ir::Instr;
using ir::Op;
using ir::Ty;

bool isInt(const Instr* instr, int64_t value) { return instr->isConst() && instr->imm == value; }

bool isFloat(const Instr* instr, double value) {
  return instr->isConst() && instr->imm == std::bit_cast<int64_t>(value);
}

// Dividing by a power of two and multiplying by its inverse round the same way,
// because the inverse is exact.
bool hasExactInverse(double x) {
  int exponent;
  return std::abs(std::frexp(x, &exponent)) == 0.5 && std::isnormal(1 / x);
}

Instr* simplifyNot(Instr& instr) {
  Instr* operand = instr.args[0];
  if (operand->op == Op::Not) return operand->args[0];
  // Only for ints: with a NaN, neither a < b nor b <= a holds.
  if (operand->op == Op::Lt || operand->op == Op::Le) {
    instr.op = operand->op == Op::Lt ? Op::Le : Op::Lt;
    instr.args = {operand->args[1], operand->args[0]};
  }
  return nullptr;
}

Instr* simplifyBinary(Instr& instr, const MakeConst& makeConst) {
  Instr*& a = instr.args[0];
  Instr*& b = instr.args[1];
  switch (instr.op) {
    case Op::Sub:
      if (a == b) return makeConst(Ty::I64, 0);
      if (b->isConst()) {  // one form for both, so that sums of constants meet
        instr.op = Op::Add;
        b = makeConst(Ty::I64, wrapSub(0, b->imm));
        return simplifyBinary(instr, makeConst);
      }
      return nullptr;
    case Op::Add:
      if (a->isConst()) std::swap(a, b);
      if (isInt(b, 0)) return a;
      if (b->isConst() && a->op == Op::Add && a->args[1]->isConst()) {
        b = makeConst(Ty::I64, wrapAdd(a->args[1]->imm, b->imm));
        a = a->args[0];
        return isInt(b, 0) ? a : nullptr;
      }
      return nullptr;
    case Op::Mul:
      if (a->isConst()) std::swap(a, b);
      if (isInt(b, 1)) return a;
      if (isInt(b, 0)) return b;
      return nullptr;
    case Op::Div: return isInt(b, 1) ? a : nullptr;
    case Op::Mod: return isInt(b, 1) || isInt(b, -1) ? makeConst(Ty::I64, 0) : nullptr;
    case Op::And:
      if (a->isConst()) std::swap(a, b);
      if (a == b || isInt(b, -1)) return a;
      return isInt(b, 0) ? b : nullptr;
    case Op::Or:
      if (a->isConst()) std::swap(a, b);
      return a == b || isInt(b, 0) ? a : nullptr;
    case Op::Xor:
      if (a->isConst()) std::swap(a, b);
      if (a == b) return makeConst(Ty::I64, 0);
      return isInt(b, 0) ? a : nullptr;
    case Op::Shl:
    case Op::Sar:
    case Op::Shr: return b->isConst() && (b->imm & 63) == 0 ? a : nullptr;
    case Op::Lt: return a == b ? makeConst(Ty::Bool, 0) : nullptr;
    case Op::Le: return a == b ? makeConst(Ty::Bool, 1) : nullptr;
    case Op::Eq:
      if (a == b) return makeConst(Ty::Bool, 1);
      if (a->isConst()) std::swap(a, b);
      if (a->ty == Ty::Ref && isInt(b, 0) && isNeverNull(a)) return makeConst(Ty::Bool, 0);
      if (a->ty == Ty::Bool && isInt(b, 1)) return a;
      if (a->ty == Ty::Bool && isInt(b, 0)) {
        instr.op = Op::Not;
        instr.args = {a};
      }
      return nullptr;
    // x + 0.0 is not here: it turns -0.0 into 0.0.
    case Op::FSub: return isFloat(b, 0.0) ? a : nullptr;
    case Op::FMul:
      if (a->isConst()) std::swap(a, b);
      return isFloat(b, 1.0) ? a : nullptr;
    case Op::FDiv:
      if (isFloat(b, 1.0)) return a;
      if (b->isConst() && hasExactInverse(std::bit_cast<double>(b->imm))) {
        instr.op = Op::FMul;
        b = makeConst(Ty::F64, std::bit_cast<int64_t>(1 / std::bit_cast<double>(b->imm)));
      }
      return nullptr;
    default: return nullptr;
  }
}

}  // namespace

bool isNeverNull(const Instr* instr) {
  switch (instr->op) {
    case Op::NewStruct:
    case Op::NewArray:
    case Op::NewClosure:
    case Op::NewCell:
    case Op::String:
    case Op::StaticClosure:
    case Op::EmptyVariant:
    case Op::Closure:
    case Op::Payload: return true;
    default: return false;
  }
}

Instr* simplify(Instr& instr, const MakeConst& makeConst) {
  if (instr.isConst()) return nullptr;
  if (instr.has(ir::kPure | ir::kGuard) && !instr.args.empty() &&
      std::ranges::all_of(instr.args, &Instr::isConst)) {
    std::vector<int64_t> operands;
    for (const Instr* arg : instr.args) operands.push_back(arg->imm);
    if (auto result = evaluate(instr, operands)) return makeConst(instr.ty, *result);
  }
  switch (instr.op) {
    case Op::Phi: {
      // Every way into the block brings the same value, or this phi itself.
      Instr* only = nullptr;
      for (Instr* arg : instr.args) {
        if (arg == &instr || arg == only) continue;
        if (only) return nullptr;
        only = arg;
      }
      return only;
    }
    case Op::Not: return simplifyNot(instr);
    case Op::Select:
      if (instr.args[0]->isConst()) return instr.args[instr.args[0]->imm ? 1 : 2];
      return instr.args[1] == instr.args[2] ? instr.args[1] : nullptr;
    case Op::Neg:
    case Op::FNeg: return instr.args[0]->op == instr.op ? instr.args[0]->args[0] : nullptr;
    case Op::Payload:
    case Op::CheckNonZero:
      return instr.args[0]->isConst() && instr.args[0]->imm != 0 ? instr.args[0] : nullptr;
    case Op::EnumNumber: {
      const Instr* object = instr.args[0];
      bool isKnown = object->op == Op::NewStruct || object->op == Op::EmptyVariant;
      return isKnown ? object->args[0] : nullptr;
    }
    case Op::EnumGet: {
      // In code that never runs, the object can be another variant.
      const Instr* object = instr.args[0];
      bool isNew = object->op == Op::NewStruct && object->type == instr.type;
      return isNew ? object->args[instr.imm] : nullptr;
    }
    case Op::Capture:
      return instr.args[0]->op == Op::NewClosure ? instr.args[0]->args[instr.imm] : nullptr;
    default: return instr.args.size() == 2 ? simplifyBinary(instr, makeConst) : nullptr;
  }
}

}  // namespace loonie::opt
