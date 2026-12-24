#include "native/mir.h"

#include <bit>
#include <cmath>

namespace loonie::native {
namespace {

// What arm64 can encode as the operand of and, orr and eor: a pattern of 2, 4, ... 64
// bits that is repeated to fill the register, and that is a single run of ones when
// seen as a circle.
bool isRepeatedRunOfOnes(int64_t value) {
  auto bits = static_cast<uint64_t>(value);
  if (bits == 0 || ~bits == 0) return false;
  int size = 64;
  while (size > 2 && bits == std::rotr(bits, size / 2)) size /= 2;
  // The number of places where a one follows a zero, in all copies of the pattern.
  return std::popcount(bits & ~std::rotl(bits, 1)) == 64 / size;
}

}  // namespace

// What arm64 can put into a float register directly: n / 16 * 2^e with n from 16 to 31
// and e from -3 to 4.
bool isSmallFloat(double value) {
  int exponent;
  double mantissa = std::abs(std::frexp(value, &exponent)) * 32;
  // Zero, infinity and NaN have no such mantissa.
  return mantissa >= 16 && mantissa < 32 && mantissa == std::floor(mantissa) && exponent >= -2 &&
         exponent <= 5;
}


Cond negate(Cond cond) {
  switch (cond) {
    case Cond::Equal: return Cond::NotEqual;
    case Cond::NotEqual: return Cond::Equal;
    case Cond::Less: return Cond::GreaterEqual;
    case Cond::LessEqual: return Cond::Greater;
    case Cond::Greater: return Cond::LessEqual;
    case Cond::GreaterEqual: return Cond::Less;
    case Cond::Below: return Cond::AboveEqual;
    case Cond::AboveEqual: return Cond::Below;
    case Cond::FEqual: return Cond::FNotEqual;
    case Cond::FNotEqual: return Cond::FEqual;
    case Cond::FLess: return Cond::FNotLess;
    case Cond::FNotLess: return Cond::FLess;
    case Cond::FLessEqual: return Cond::FNotLessEqual;
    case Cond::FNotLessEqual: return Cond::FLessEqual;
  }
  return cond;
}

bool Target::fitsImmediate(MOp op, int64_t imm) const {
  bool isX64 = arch == Arch::X64;
  bool fits32 = imm > INT32_MIN && imm <= INT32_MAX;
  switch (op) {
    case MOp::Add:
    case MOp::Sub:
    case MOp::Set: return isX64 ? fits32 : imm > -4096 && imm < 4096;
    case MOp::Mul: return isX64 && fits32;
    case MOp::And:
    case MOp::Or:
    case MOp::Xor: return isX64 ? fits32 : isRepeatedRunOfOnes(imm);
    case MOp::LoadByte:
    case MOp::StoreByte: return isX64 ? fits32 : imm >= 0 && imm < 4096;
    case MOp::Load:
    case MOp::Store: return isX64 ? fits32 : imm >= 0 && imm <= 32760 && imm % 8 == 0;
    default: return false;
  }
}

bool Target::canStore(int64_t constant) const {
  return arch == Arch::X64 ? constant == static_cast<int32_t>(constant) : constant == 0;
}

bool Target::isCheap(int64_t bits, bool isFloat) const {
  // Even a short instruction keeps one of the float units busy in every round.
  if (isFloat) return false;
  if (arch == Arch::X64) return true;
  // One 16-bit piece can be set, and all others are 0 or all others are 1.
  auto piecesBesides = [&](int64_t filler) {
    int count = 0;
    for (int shift = 0; shift < 64; shift += 16) count += (bits >> shift & 0xffff) != filler;
    return count;
  };
  return piecesBesides(0) <= 1 || piecesBesides(0xffff) <= 1;
}

Target Target::withFewRegisters() const {
  Target few = *this;
  few.allocatable.clear();
  int counts[2][2] = {};
  for (Reg reg : allocatable) {
    int& count = counts[reg >= kFirstFloat][(callerSaved & maskOf(reg)) != 0];
    if (count++ < 2) few.allocatable.push_back(reg);
  }
  return few;
}

}  // namespace loonie::native
