// A second version of a loop that does several rounds at once and stands in front of the old
// one. This is what the passes vector-loops and count-bytes have in common:
//
//   outside -> conditions -> fast loop -> exit -> joined -> old loop
//                    \______________________________/
//
// How far the fast loop can go is computed before it starts, from the end of the loop and the
// lengths of the arrays, so it checks no index. The old loop does the rest. That is at least one
// round, so all values that are needed behind the loop still come from there, and so does the
// error if an index is out of range.
#pragma once

#include <cstdint>
#include <optional>
#include <unordered_map>
#include <vector>

#include "ir/ir.h"
#include "opt/facts.h"

namespace loonie::opt {

// `for counter in start..end`, in the form that loop rotation leaves: the test is at the end.
struct CountedLoop {
  ir::Block* header;
  ir::Block* last;     // has the test
  ir::Block* outside;  // where the loop is entered from
  ir::Instr* counter;
  ir::Instr* start;
  ir::Instr* end;      // after the first round, the counter is below this
  int64_t lowestStart = 0, lowestEnd = 0;  // as far as is known, see learnLimits()

  // Null if the loop has another form.
  static std::optional<CountedLoop> find(ir::Block* header, ir::Block* last);

  // Asks before the first change, because the facts refer to the old code.
  void learnLimits(Facts& facts);
  // On the way into the loop. Its own checks have not happened there.
  Facts::Point entry() const;
};

// The counter plus `offset` is an index of something with this length.
struct IndexCheck {
  ir::Instr* length;
  int64_t offset;
};
// The largest distance from the counter to an index. So no sum overflows.
constexpr int64_t kFarthest = 1 << 20;

// The offset of `instr` if it is the counter plus a constant. `offsets` has those known so far.
std::optional<int64_t> offsetFromCounter(
    const ir::Instr& instr, const std::unordered_map<const ir::Instr*, int64_t>& offsets);

// Writes it. First come the conditions, then begin(), what the loop carries, its work, and end().
class FastLoop {
 public:
  // `others` are the phis of the header besides the counter.
  FastLoop(ir::Function& function, const CountedLoop& loop, std::vector<ir::Instr*> others = {});

  // `like` gives the place in the source.
  ir::Instr* emit(ir::Block* block, ir::Op op, ir::Ty ty, std::vector<ir::Instr*> args,
                  const ir::Instr& like);
  ir::Block* front() const { return front_; }  // the end of the conditions
  ir::Block* body() const { return body_; }
  ir::Block* exit() const { return exit_; }    // runs once, after the fast loop
  ir::Instr* number(int64_t value) { return constant(ir::Ty::I64, value); }
  ir::Instr* constant(ir::Ty ty, int64_t bits);  // in front of the loop

  // Unless this holds, everything is left to the old loop.
  void require(ir::Instr* condition);
  // Begins with the loop, which does so many rounds at once.
  void begin(int64_t rounds, const std::vector<IndexCheck>& checks);
  ir::Instr* counter() const { return counter_; }

  // The first value of one of the other phis.
  ir::Instr* start(size_t other) const { return starts_[other + 1]; }
  // A value that changes from one turn of the fast loop to the next. All of them come before
  // anything else in the body.
  ir::Instr* carry(ir::Instr* first) {
    return emit(body_, ir::Op::Phi, first->ty, {first}, *first);
  }
  static void setNext(ir::Instr* carried, ir::Instr* next) { carried->args.push_back(next); }

  // Takes the values that the other phis have after the fast loop. If `again` is there and true,
  // they do not count, and the old loop does all rounds.
  void end(std::vector<ir::Instr*> others, ir::Instr* again = nullptr);

 private:
  ir::Instr* findLast(const std::vector<IndexCheck>& checks);
  // The end of the loop or a length. If it is a constant, it may have been made in the loop.
  ir::Instr* inFront(ir::Instr* value) { return value->isConst() ? number(value->imm) : value; }

  ir::Function& function_;
  const CountedLoop& loop_;
  ir::Block* front_;
  ir::Block* body_ = nullptr;
  ir::Block* exit_ = nullptr;
  ir::Block* joined_;
  int64_t rounds_ = 0;
  ir::Instr* counter_ = nullptr;
  ir::Instr* lastStart_ = nullptr;  // the last value of the counter that the fast loop can take
  // The same phis in the old header, with their first values, and in `joined_`.
  std::vector<ir::Instr*> old_, starts_, inJoined_;
};

}  // namespace loonie::opt
