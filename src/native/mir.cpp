#include "native/mir.h"

namespace loonie::native {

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
  switch (op) {
    case MOp::Add:
    case MOp::Sub:
    case MOp::Set: return imm > -4096 && imm < 4096;
    case MOp::Load:
    case MOp::Store: return imm >= 0 && imm <= 32760 && imm % 8 == 0;
    case MOp::Shl:
    case MOp::Sar:
    case MOp::Shr: return imm >= 0 && imm < 64;
    default: return false;
  }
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
