// Live intervals: where in the code each value is needed. Input for the register
// allocator.
#pragma once

#include <climits>
#include <vector>

#include "native/mir.h"

namespace loonie::native {

// Positions count through the code in layout order. Instruction number i reads its
// operands at 2i and writes its result at 2i + 1. Every block starts with a number
// that has no instruction, where its phis are defined.
constexpr int kNever = INT_MAX;

struct Range {
  int from, to;  // `to` is not included
};

// Sorted ranges that do not touch. The gaps are stretches of code where the value is
// not needed, although it is needed again further down in the layout.
struct Interval {
  Reg reg;                 // the virtual register it belongs to
  std::vector<Range> ranges;
  std::vector<int> uses;   // positions of reads and writes, sorted

  Reg assigned = kNoReg;   // the real register, or kNoReg for the stack slot

  int start() const { return ranges.front().from; }
  int end() const { return ranges.back().to; }
  bool covers(int position) const;
  int nextUse(int position) const;  // at or after `position`, or kNever
};

// The first position that both contain, or kNever.
int firstOverlap(const std::vector<Range>& a, const std::vector<Range>& b);

struct Liveness {
  std::vector<int> blockStart;             // by block, and one more entry for the end
  std::vector<Interval> values;            // by virtual register, counted from kFirstVirtual
  std::vector<std::vector<Range>> fixed;   // by real register: where the code itself needs it
  std::vector<std::vector<Reg>> liveIn;    // by block, without its phis
};
Liveness analyzeLiveness(const MFunction& function);

}  // namespace loonie::native
