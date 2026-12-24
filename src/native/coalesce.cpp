#include "native/coalesce.h"

#include <algorithm>
#include <array>
#include <iterator>
#include <numeric>

#include "native/intervals.h"

namespace loonie::native {
namespace {

// A phi is a copy on every way into its block. In `i = i + 1`, the old and the new value
// are never needed at the same time, and with one register for both there is nothing to
// copy. Register hints alone cannot promise that: the phi comes first in the scan, when
// nobody knows yet where the new value is going to be.
class Coalescer {
 public:
  Coalescer(MFunction& function, const Target& target)
      : function_(function), live_(analyzeLiveness(function)), leader_(live_.values.size()) {
    std::iota(leader_.begin(), leader_.end(), 0);
    findCalls(target);
    countSurvivors();
  }

  void run() {
    struct Copy { Reg to, from; int depth; };
    std::vector<Copy> copies;
    for (const MBlock& block : function_.blocks) {
      for (const MPhi& phi : block.phis) {
        for (size_t p = 0; p < phi.args.size(); ++p) {
          int depth = std::min(block.loopDepth, function_.blocks[block.preds[p]].loopDepth);
          copies.push_back({phi.def, phi.args[p], depth});
        }
      }
    }
    // The copies in the innermost loops first, because a merge can rule out another one.
    std::ranges::stable_sort(copies, std::greater(), &Copy::depth);
    for (const Copy& copy : copies) merge(copy.to, copy.from, copy.depth > 0);
    rename();
  }

 private:
  static size_t index(Reg reg) { return reg - kFirstVirtual; }
  std::vector<Range>& rangesOf(size_t i) { return live_.values[i].ranges; }

  void findCalls(const Target& target) {
    for (size_t b = 0; b < function_.blocks.size(); ++b) {
      int position = live_.blockStart[b];
      for (const MInstr& instr : function_.blocks[b].instrs) {
        position += 2;
        if (instr.clobbers == target.callerSaved) calls_.push_back({position + 1, position + 2});
      }
    }
  }

  // A value that is needed on both sides of a call gets a register that the function has
  // to save first. So the most such values at one time tell how many it saves.
  void countSurvivors() {
    survives_.resize(live_.values.size());
    for (std::vector<int>& counts : survivors_) counts.resize(live_.blockStart.back() + 1);
    for (size_t i = 0; i < live_.values.size(); ++i) {
      survives_[i] = firstOverlap(rangesOf(i), calls_) != kNever;
      if (!survives_[i]) continue;
      for (Range range : rangesOf(i)) {
        ++survivors_[function_.isFloat[i]][range.from];
        --survivors_[function_.isFloat[i]][range.to];
      }
    }
    for (int kind : {0, 1}) {
      std::vector<int>& counts = survivors_[kind];
      std::partial_sum(counts.begin(), counts.end(), counts.begin());
      most_[kind] = std::ranges::max(counts);
    }
  }

  // Lets value `i` survive as well, because it will share a register with one that does.
  // Returns false, and changes nothing, if the function had to save one more for that.
  bool addSurvivor(size_t i) {
    int kind = function_.isFloat[i];
    std::vector<int>& counts = survivors_[kind];
    for (Range range : rangesOf(i)) {
      auto most = std::max_element(counts.begin() + range.from, counts.begin() + range.to);
      if (*most >= most_[kind]) return false;
    }
    for (Range range : rangesOf(i)) {
      for (int at = range.from; at < range.to; ++at) ++counts[at];
    }
    survives_[i] = true;
    return true;
  }

  size_t find(size_t i) {
    while (leader_[i] != i) i = leader_[i] = leader_[leader_[i]];
    return i;
  }

  void merge(Reg a, Reg b, bool isInLoop) {
    size_t to = find(index(a));
    size_t from = find(index(b));
    // Stack maps are about registers, so a reference never shares one with a number.
    if (to == from || function_.isRef[to] != function_.isRef[from]) return;
    if (firstOverlap(rangesOf(to), rangesOf(from)) != kNever) return;
    // To save a register costs more than a copy that runs only once.
    if (survives_[to] != survives_[from] && !addSurvivor(survives_[to] ? from : to)) {
      if (!isInLoop) return;
    }
    std::vector<Range> all;
    std::ranges::merge(rangesOf(to), rangesOf(from), std::back_inserter(all), {}, &Range::from,
                       &Range::from);
    rangesOf(to) = std::move(all);
    rangesOf(from).clear();
    survives_[to] = survives_[to] || survives_[from];
    leader_[from] = to;
  }

  void rename() {
    auto update = [&](Reg& reg) {
      if (isVirtual(reg)) reg = kFirstVirtual + static_cast<Reg>(find(index(reg)));
    };
    for (MBlock& block : function_.blocks) {
      for (MPhi& phi : block.phis) {
        update(phi.def);
        std::ranges::for_each(phi.args, update);
      }
      std::erase_if(block.phis, [](const MPhi& phi) {
        return std::ranges::all_of(phi.args, [&](Reg arg) { return arg == phi.def; });
      });
      for (MInstr& instr : block.instrs) {
        for (Reg* reg : {&instr.def, &instr.a, &instr.b, &instr.c, &instr.d}) update(*reg);
        std::ranges::for_each(instr.keepAlive, update);
      }
    }
  }

  MFunction& function_;
  Liveness live_;
  std::vector<size_t> leader_;  // by value: another one that it was merged with, or itself
  std::vector<Range> calls_;    // where they destroy registers
  std::vector<char> survives_;  // by value: whether it is needed on both sides of a call
  std::array<std::vector<int>, 2> survivors_;  // for integers and floats: how many, by position
  std::array<int, 2> most_ = {};
};

}  // namespace

void coalescePhis(MFunction& function, const Target& target) {
  Coalescer(function, target).run();
}

}  // namespace loonie::native
