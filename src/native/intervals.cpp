#include "native/intervals.h"

#include <algorithm>
#include <bit>

namespace loonie::native {

bool Interval::covers(int position) const {
  auto after = std::ranges::upper_bound(ranges, position, {}, &Range::from);
  return after != ranges.begin() && position < std::prev(after)->to;
}

int Interval::nextUse(int position) const {
  auto use = std::ranges::lower_bound(uses, position);
  return use == uses.end() ? kNever : *use;
}

int firstOverlap(const std::vector<Range>& a, const std::vector<Range>& b) {
  if (a.empty() || b.empty()) return kNever;
  // Start at the first range of each that ends after the other one begins.
  auto i = std::ranges::upper_bound(a, b.front().from, {}, &Range::to);
  auto j = std::ranges::upper_bound(b, a.front().from, {}, &Range::to);
  while (i != a.end() && j != b.end()) {
    int from = std::max(i->from, j->from);
    if (from < std::min(i->to, j->to)) return from;
    if (i->to < j->to) ++i; else ++j;
  }
  return kNever;
}

namespace {

// One bit per virtual register.
class BitSet {
 public:
  explicit BitSet(size_t size = 0) : words_((size + 63) / 64) {}
  void add(size_t i) { words_[i / 64] |= uint64_t{1} << (i % 64); }
  void remove(size_t i) { words_[i / 64] &= ~(uint64_t{1} << (i % 64)); }
  // Adds everything in `other` that is not in `except`. Returns whether that changed it.
  bool addAll(const BitSet& other, const BitSet& except) {
    bool changed = false;
    for (size_t i = 0; i < words_.size(); ++i) {
      uint64_t word = words_[i] | (other.words_[i] & ~except.words_[i]);
      changed |= word != words_[i];
      words_[i] = word;
    }
    return changed;
  }
  template <typename F>
  void forEach(F body) const {
    for (size_t i = 0; i < words_.size(); ++i) {
      for (uint64_t word = words_[i]; word; word &= word - 1) {
        body(i * 64 + std::countr_zero(word));
      }
    }
  }

 private:
  std::vector<uint64_t> words_;
};

template <typename F>
void forEachUse(const MInstr& instr, F body) {
  if (instr.a != kNoReg) body(instr.a);
  if (instr.b != kNoReg) body(instr.b);
  if (instr.c != kNoReg) body(instr.c);
  if (instr.d != kNoReg) body(instr.d);
}

class Analysis {
 public:
  explicit Analysis(const MFunction& function)
      : function_(function), valueCount_(function.isFloat.size()) {}

  Liveness run() {
    findLiveIn();
    out_.values.resize(valueCount_);
    for (size_t i = 0; i < valueCount_; ++i) {
      out_.values[i].reg = kFirstVirtual + static_cast<int>(i);
    }
    out_.fixed.resize(kFirstVirtual);
    int position = 0;
    for (const MBlock& block : function_.blocks) {
      out_.blockStart.push_back(position);
      position += 2 * (static_cast<int>(block.instrs.size()) + 1);
    }
    out_.blockStart.push_back(position);
    // Backwards, so that every new range comes before the ones that exist. They are
    // collected in reverse and turned around at the end.
    for (size_t b = function_.blocks.size(); b-- > 0;) buildRanges(b);
    for (Interval& value : out_.values) {
      std::ranges::reverse(value.ranges);
      std::ranges::reverse(value.uses);
    }
    for (auto& ranges : out_.fixed) std::ranges::reverse(ranges);
    return std::move(out_);
  }

 private:
  static size_t index(Reg reg) { return reg - kFirstVirtual; }

  void findLiveIn() {
    size_t count = function_.blocks.size();
    std::vector<BitSet> defined(count, BitSet(valueCount_));
    liveIn_.assign(count, BitSet(valueCount_));
    liveOut_.assign(count, BitSet(valueCount_));
    for (size_t b = 0; b < count; ++b) {
      const MBlock& block = function_.blocks[b];
      BitSet& in = liveIn_[b];
      for (size_t i = block.instrs.size(); i-- > 0;) {
        const MInstr& instr = block.instrs[i];
        if (isVirtual(instr.def)) {
          defined[b].add(index(instr.def));
          in.remove(index(instr.def));
        }
        forEachUse(instr, [&](Reg reg) {
          if (isVirtual(reg)) in.add(index(reg));
        });
        for (Reg reg : instr.keepAlive) in.add(index(reg));
      }
      for (const MPhi& phi : block.phis) {
        defined[b].add(index(phi.def));
        in.remove(index(phi.def));
        // A phi reads its operands at the end of the predecessors.
        for (size_t p = 0; p < phi.args.size(); ++p) {
          liveOut_[block.preds[p]].add(index(phi.args[p]));
        }
      }
    }
    const BitSet nothing(valueCount_);
    bool changed = true;
    while (changed) {
      changed = false;
      for (size_t b = count; b-- > 0;) {
        for (int succ : function_.blocks[b].succs) {
          liveOut_[b].addAll(liveIn_[succ], nothing);
        }
        changed |= liveIn_[b].addAll(liveOut_[b], defined[b]);
      }
    }
    for (const BitSet& in : liveIn_) {
      auto& list = out_.liveIn.emplace_back();
      in.forEach([&](size_t i) { list.push_back(kFirstVirtual + static_cast<int>(i)); });
    }
  }

  // Ranges are stored last one first while they are being built.
  static void addRange(std::vector<Range>& ranges, int from, int to) {
    if (!ranges.empty() && ranges.back().from <= to) {
      ranges.back().from = std::min(ranges.back().from, from);
      ranges.back().to = std::max(ranges.back().to, to);
    } else {
      ranges.push_back({from, to});
    }
  }

  void buildRanges(size_t b) {
    const MBlock& block = function_.blocks[b];
    int start = out_.blockStart[b];
    int end = out_.blockStart[b + 1];
    liveOut_[b].forEach([&](size_t i) { addRange(out_.values[i].ranges, start, end); });
    // Real registers are never live from one block to the next.
    std::vector<int> fixedUntil(kFirstVirtual, -1);

    for (size_t i = block.instrs.size(); i-- > 0;) {
      const MInstr& instr = block.instrs[i];
      int position = start + 2 * (static_cast<int>(i) + 1);
      auto defineFixed = [&](Reg reg) {
        addRange(out_.fixed[reg], position + 1, std::max(fixedUntil[reg], position + 2));
        fixedUntil[reg] = -1;
      };
      auto useFixed = [&](Reg reg) {
        fixedUntil[reg] = std::max(fixedUntil[reg], position + 1);
      };
      for (RegMask mask = instr.clobbers; mask; mask &= mask - 1) {
        defineFixed(std::countr_zero(mask));
      }
      if (isVirtual(instr.def)) {
        Interval& value = out_.values[index(instr.def)];
        if (value.ranges.empty() || value.ranges.back().from > position + 1) {
          addRange(value.ranges, position + 1, position + 2);  // never read
        } else {
          value.ranges.back().from = position + 1;
        }
        value.uses.push_back(position + 1);
      } else if (instr.def != kNoReg) {
        defineFixed(instr.def);
      }
      for (RegMask mask = instr.uses; mask; mask &= mask - 1) useFixed(std::countr_zero(mask));
      forEachUse(instr, [&](Reg reg) {
        if (!isVirtual(reg)) return useFixed(reg);
        Interval& value = out_.values[index(reg)];
        addRange(value.ranges, start, position + 1);
        if (value.uses.empty() || value.uses.back() != position) value.uses.push_back(position);
      });
      for (Reg reg : instr.keepAlive) {
        addRange(out_.values[index(reg)].ranges, start, position + 1);
      }
    }
    for (const MPhi& phi : block.phis) {
      Interval& value = out_.values[index(phi.def)];
      if (value.ranges.empty() || value.ranges.back().from > start) {
        addRange(value.ranges, start, start + 1);
      }
      value.uses.push_back(start);
    }
    // Arguments that arrive in registers.
    for (Reg reg = 0; reg < kFirstVirtual; ++reg) {
      if (fixedUntil[reg] >= 0) addRange(out_.fixed[reg], start, fixedUntil[reg]);
    }
  }

  const MFunction& function_;
  size_t valueCount_;
  std::vector<BitSet> liveIn_, liveOut_;
  Liveness out_;
};

}  // namespace

Liveness analyzeLiveness(const MFunction& function) { return Analysis(function).run(); }

}  // namespace loonie::native
