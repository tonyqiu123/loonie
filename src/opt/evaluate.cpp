#include "opt/evaluate.h"

#include <bit>
#include <cmath>

#include "value.h"

namespace loonie::opt {

using ir::Op;

std::optional<int64_t> evaluate(const ir::Instr& instr, const std::vector<int64_t>& operands) {
  auto number = [](double x) { return std::bit_cast<int64_t>(x); };
  int64_t a = operands.empty() ? 0 : operands[0];
  int64_t b = operands.size() < 2 ? 0 : operands[1];
  double x = std::bit_cast<double>(a);
  double y = std::bit_cast<double>(b);
  switch (instr.op) {
    case Op::Add: return wrapAdd(a, b);
    case Op::Sub: return wrapSub(a, b);
    case Op::Mul: return wrapMul(a, b);
    // Code that has not been removed yet can divide by zero behind a guard that fails.
    case Op::Div: return b == 0 ? std::nullopt : std::optional(wrapDiv(a, b));
    case Op::Mod: return b == 0 ? std::nullopt : std::optional(wrapMod(a, b));
    case Op::Neg: return wrapSub(0, a);
    case Op::And: return a & b;
    case Op::Or: return a | b;
    case Op::Xor: return a ^ b;
    case Op::Shl: return shiftLeft(a, b);
    case Op::Sar: return shiftRight(a, b);
    case Op::Shr: return shiftRightZero(a, b);
    case Op::FAdd: return number(x + y);
    case Op::FSub: return number(x - y);
    case Op::FMul: return number(x * y);
    case Op::FDiv: return number(x / y);
    case Op::FNeg: return number(-x);
    case Op::FSqrt: return number(std::sqrt(x));
    case Op::Lt: return a < b;
    case Op::Le: return a <= b;
    case Op::Eq: return a == b;
    case Op::FLt: return x < y;
    case Op::FLe: return x <= y;
    case Op::FEq: return x == y;
    case Op::Not: return a ^ 1;
    case Op::Select: return a ? b : operands[2];
    case Op::IntToFloat: return number(static_cast<double>(a));
    case Op::FloatToInt:
      return x >= -0x1p63 && x < 0x1p63 ? std::optional(static_cast<int64_t>(x)) : std::nullopt;
    case Op::FloatBits: return a;
    case Op::CheckNonZero:
    case Op::CheckNotEmpty: return a != 0 ? std::optional(a) : std::nullopt;
    case Op::CheckChar: return a >= 0 && a <= 255 ? std::optional(a) : std::nullopt;
    case Op::CheckFits: return x >= -0x1p63 && x < 0x1p63 ? std::optional(a) : std::nullopt;
    case Op::CheckIndex: return a >= 0 && a < b ? std::optional(a) : std::nullopt;
    default: return std::nullopt;
  }
}

}  // namespace loonie::opt
