#include "opt/strength.h"

#include <bit>
#include <unordered_map>

#include "opt/facts.h"
#include "opt/rewrite.h"

namespace loonie::opt {
namespace {

using ir::Instr;
using ir::Op;
using ir::Ty;

bool isPowerOfTwo(int64_t value) { return value > 0 && std::has_single_bit(uint64_t(value)); }
int logOf(int64_t power) { return std::countr_zero(static_cast<uint64_t>(power)); }

// What is known about the dividend.
struct Range {
  int64_t lowest;
  int64_t highest;
};

// Writes the replacement for one instruction in front of it.
class Writer {
 public:
  Writer(ir::Function& function, Instr& instr, std::vector<Instr*>& out)
      : function_(function), instr_(instr), out_(out) {}

  Instr* divide(Instr* x, int64_t divisor, const Range& range) {
    bool positive = range.lowest >= 0;
    if (divisor < 0) return emit(Op::Neg, {divide(x, -divisor, range)});
    if (divisor == 1) return x;
    if (isPowerOfTwo(divisor)) {
      return emit(Op::Sar, {roundUp(x, divisor, positive), number(logOf(divisor))});
    }
    if (auto inverse = shortInverseOf(divisor, range.highest); inverse && positive) {
      Instr* product = emit(Op::Mul, {x, number(inverse->multiplier)});
      return emit(Op::Sar, {product, number(inverse->shift)});
    }
    Inverse inverse = inverseOf(divisor);
    Instr* quotient = emit(Op::MulHigh, {x, number(inverse.multiplier)});
    if (inverse.multiplier < 0) quotient = emit(Op::Add, {quotient, x});
    if (inverse.shift > 0) quotient = emit(Op::Sar, {quotient, number(inverse.shift)});
    if (positive) return quotient;
    return emit(Op::Add, {quotient, emit(Op::Shr, {x, number(63)})});
  }

  Instr* remainder(Instr* x, int64_t divisor, const Range& range) {
    if (divisor < 0) divisor = -divisor;  // the result has the sign of x in any case
    if (isPowerOfTwo(divisor)) {
      if (range.lowest >= 0) return emit(Op::And, {x, number(divisor - 1)});
      Instr* multiple = emit(Op::And, {roundUp(x, divisor, false), number(-divisor)});
      return emit(Op::Sub, {x, multiple});
    }
    Instr* multiple = emit(Op::Mul, {divide(x, divisor, range), number(divisor)});
    return emit(Op::Sub, {x, multiple});
  }

  Instr* number(int64_t value) {
    Instr* constant = emit(Op::Const, {});
    constant->imm = value;
    return constant;
  }

  Instr* emit(Op op, std::vector<Instr*> args) {
    Instr* instr = function_.create(op, Ty::I64, std::move(args), 0, instr_.loc);
    instr->block = instr_.block;
    out_.push_back(instr);
    return instr;
  }

 private:
  // Shifts round down, but a division rounds towards zero. So a negative x needs
  // `power` - 1 added first.
  Instr* roundUp(Instr* x, int64_t power, bool positive) {
    if (positive) return x;
    Instr* sign = power == 2 ? x : emit(Op::Sar, {x, number(63)});
    return emit(Op::Add, {x, emit(Op::Shr, {sign, number(64 - logOf(power))})});
  }

  ir::Function& function_;
  Instr& instr_;
  std::vector<Instr*>& out_;
};

bool canReduce(const Instr& instr) {
  if (instr.op != Op::Mul && instr.op != Op::Div && instr.op != Op::Mod) return false;
  if (!instr.args[1]->isConst()) return false;
  int64_t by = instr.args[1]->imm;
  if (instr.op == Op::Mul) return isPowerOfTwo(by);
  return by != 0 && by != INT64_MIN;
}

}  // namespace

void reduceStrength(ir::Function& function) {
  // Ask everything before the first change, because the facts refer to the old code.
  std::unordered_map<const Instr*, Range> ranges;
  Facts facts(function);
  for (const auto& block : function.blocks) {
    for (const Instr* instr : block->instrs) {
      if (!canReduce(*instr)) continue;
      const Instr* x = instr->args[0];
      ranges[instr] = {facts.lowest(x, facts.before(instr)), facts.highest(x, facts.before(instr))};
    }
  }
  Replacements replacements(function);
  for (const auto& block : function.blocks) {
    std::vector<Instr*> out;
    for (Instr* instr : block->instrs) {
      auto found = ranges.find(instr);
      if (found == ranges.end()) {
        out.push_back(instr);
        continue;
      }
      Writer writer(function, *instr, out);
      Instr* x = instr->args[0];
      int64_t by = instr->args[1]->imm;
      Instr* result = instr->op == Op::Mul   ? writer.emit(Op::Shl, {x, writer.number(logOf(by))})
                      : instr->op == Op::Div ? writer.divide(x, by, found->second)
                                             : writer.remainder(x, by, found->second);
      replacements.replace(instr, result);
    }
    block->instrs = std::move(out);
  }
  replacements.apply();
}

Inverse inverseOf(int64_t divisor) {
  constexpr uint64_t kHalf = uint64_t{1} << 63;
  auto d = static_cast<uint64_t>(divisor);
  uint64_t limit = kHalf - 1 - kHalf % d;
  uint64_t q1 = kHalf / limit, r1 = kHalf % limit;
  uint64_t q2 = kHalf / d, r2 = kHalf % d;
  int power = 63;
  uint64_t delta;
  do {
    ++power;
    q1 *= 2;
    r1 *= 2;
    if (r1 >= limit) ++q1, r1 -= limit;
    q2 *= 2;
    r2 *= 2;
    if (r2 >= d) ++q2, r2 -= d;
    delta = d - r2;
  } while (q1 < delta || (q1 == delta && r1 == 0));
  return {static_cast<int64_t>(q2 + 1), power - 64};
}

std::optional<Inverse> shortInverseOf(int64_t divisor, int64_t highest) {
  if (isPowerOfTwo(divisor) || divisor > INT32_MAX || highest > INT32_MAX) return std::nullopt;
  for (int shift = logOf(std::bit_floor(uint64_t(divisor)));; ++shift) {
    int64_t power = int64_t{1} << shift;
    int64_t multiplier = power / divisor + 1;  // rounded up
    if (multiplier > INT32_MAX) return std::nullopt;
    // Instead of x / divisor, this computes x * multiplier / power. That is too much by
    // x * excess / (divisor * power), which must not reach the next multiple of 1 / divisor.
    int64_t excess = multiplier * divisor - power;
    if (excess * highest < power) return Inverse{multiplier, shift};
  }
}

}  // namespace loonie::opt
