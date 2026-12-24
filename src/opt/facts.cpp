#include "opt/facts.h"

#include <algorithm>
#include <limits>
#include <utility>

#include "opt/simplify.h"

namespace loonie::opt {
namespace {

using ir::Block;
using ir::Instr;
using ir::Op;

constexpr int64_t kMin = std::numeric_limits<int64_t>::min();
constexpr int64_t kMax = std::numeric_limits<int64_t>::max();
constexpr int64_t kLongest = int64_t{1} << 48;  // no array or string can be this long
// Longer proofs are not worth the time.
constexpr int kMaxDepth = 12;
constexpr int kMaxSteps = 1000;

// Checks return the value that they have checked.
const Instr* strip(const Instr* value) {
  while (value->op == Op::CheckIndex || value->op == Op::CheckNonZero ||
         value->op == Op::CheckNotEmpty || value->op == Op::CheckChar) {
    value = value->args[0];
  }
  return value;
}

bool isLength(const Instr* value) {
  return value->op == Op::ArrayLen || value->op == Op::StringLen;
}

// x if `value` is x / 2 or x >> 1, else null.
const Instr* halved(const Instr* value) {
  bool isDivision = value->op == Op::Div;
  if (!isDivision && value->op != Op::Sar && value->op != Op::Shr) return nullptr;
  const Instr* by = value->args[1];
  return by->isConst() && by->imm == (isDivision ? 2 : 1) ? value->args[0] : nullptr;
}

int64_t clampedAdd(int64_t a, int64_t b) {
  int64_t sum;
  if (__builtin_add_overflow(a, b, &sum)) return a > 0 ? kMax : kMin;
  return sum;
}

// Keeps count of how deep the search is.
struct Deeper {
  explicit Deeper(int& depth) : depth(depth) { ++depth; }
  ~Deeper() { --depth; }
  int& depth;
};

}  // namespace

Facts::Facts(const ir::Function& function) : dominators_(function) {
  for (const auto& block : function.blocks) {
    int position = 0;
    for (const Instr* instr : block->instrs) position_[instr] = position++;
  }
  for (const auto& block : function.blocks) {
    learnFromBranch(block.get());
    for (const Instr* instr : block->instrs) {
      Point after{block.get(), position_[instr] + 1};
      if (instr->op == Op::CheckNotEmpty) add(nullptr, strip(instr->args[0]), 1, after);
      if (instr->op == Op::CheckChar) {
        add(nullptr, strip(instr->args[0]), 0, after);
        add(strip(instr->args[0]), nullptr, -255, after);
      }
      if (instr->op != Op::CheckIndex) continue;
      add(strip(instr->args[0]), strip(instr->args[1]), 1, after);
      // The index is not negative either.
      add(nullptr, strip(instr->args[0]), 0, after);
    }
  }
}

// `left` or `right` can be null, which stands for the number 0.
void Facts::add(const Instr* left, const Instr* right, int64_t offset, Point since) {
  Relation relation{left, right, offset, since};
  if (left) byLeft_[left].push_back(relation);
  if (right) byRight_[right].push_back(relation);
}

void Facts::learnFromBranch(const Block* block) {
  const Instr* branch = block->terminator();
  if (branch->op != Op::Branch || block->succs[0] == block->succs[1]) return;
  for (int side : {0, 1}) {
    const Block* next = block->succs[side];
    // If there is no other way into the next block, the outcome is known from there on.
    // Otherwise, only on the way.
    Point since = next->preds.size() == 1
                      ? Point{next, 0}
                      : Point{block, static_cast<int>(block->instrs.size()), next};
    learnFromComparison(branch->args[0], side == 0, since);
  }
}

void Facts::learnFromComparison(const Instr* condition, bool outcome, Point since) {
  while (condition->op == Op::Not) {
    condition = condition->args[0];
    outcome = !outcome;
  }
  if (condition->op != Op::Lt && condition->op != Op::Le && condition->op != Op::Eq) return;
  const Instr* a = strip(condition->args[0]);
  const Instr* b = strip(condition->args[1]);
  if (a->ty != ir::Ty::I64) return;
  if (condition->op == Op::Eq) {
    if (!outcome) return;
    add(a, b, 0, since);
    add(b, a, 0, since);
    return;
  }
  int64_t strict = condition->op == Op::Lt ? 1 : 0;
  // The opposite of a < b is b <= a, and that of a <= b is b < a.
  if (outcome) {
    add(a, b, strict, since);
  } else {
    add(b, a, 1 - strict, since);
  }
}

Facts::Point Facts::before(const Instr* instr) const {
  return {instr->block, position_.at(instr)};
}

Facts::Point Facts::edge(const Instr* phi, size_t i) const {
  const Block* pred = phi->block->preds[i];
  return {pred, static_cast<int>(pred->instrs.size()), phi->block};
}

bool Facts::comesBack(const Instr* phi, size_t i) const {
  return dominators_.dominates(phi->block, phi->block->preds[i]);
}

bool Facts::holds(const Relation& relation, Point at) const {
  const Point& since = relation.since;
  if (since.next) return since.block == at.block && since.next == at.next;
  if (since.block == at.block) return since.index <= at.index;
  return dominators_.dominates(since.block, at.block);
}

void Facts::startQuestion() {
  steps_ = 0;
  known_ = {};  // some can be from a search that ran out of time
}

bool Facts::outOfTime() { return depth_ > kMaxDepth || ++steps_ > kMaxSteps; }

template <typename F>
auto Facts::assuming(F body) {
  Answers before = std::exchange(known_, {});
  auto answer = body();
  known_ = std::move(before);
  return answer;
}

template <typename F>
bool Facts::any(const std::unordered_map<const Instr*, std::vector<Relation>>& map,
                const Instr* value, Point at, F body) const {
  auto found = map.find(value);
  if (found == map.end()) return false;
  for (const Relation& relation : found->second) {
    if (holds(relation, at) && body(relation)) return true;
  }
  return false;
}

int64_t Facts::lowest(const Instr* value, Point at) {
  startQuestion();
  return lowestSoFar(value, at);
}

int64_t Facts::highest(const Instr* value, Point at) {
  startQuestion();
  return highestSoFar(value, at);
}

bool Facts::isLess(const Instr* value, const Instr* length, Point at) {
  startQuestion();
  length_ = strip(length);
  return isLess(value, 0, length, at);
}

// Binary searches compute it as low + (high - low) / 2 or as (low + high) / 2.
std::optional<Facts::Middle> Facts::middle(const Instr* value, Point at) {
  std::vector<std::pair<const Instr*, const Instr*>> orders;
  const Instr* sum = halved(value);
  if (sum && sum->op == Op::Add) {
    orders = {{sum->args[0], sum->args[1]}, {sum->args[1], sum->args[0]}};
  } else if (value->op == Op::Add) {
    for (int i : {0, 1}) {
      const Instr* distance = halved(value->args[i]);
      if (!distance || distance->op != Op::Sub) continue;
      if (strip(distance->args[1]) != strip(value->args[1 - i])) continue;
      orders.push_back({distance->args[1], distance->args[0]});
    }
  }
  for (auto [low, high] : orders) {
    if (lowestSoFar(low, at) < 0) continue;
    // The sum of the two must not wrap around.
    if (sum && highestSoFar(high, at) > kMax / 2) continue;
    if (int64_t least = gap(low, high, at); least >= 0) return Middle{low, high, least};
  }
  return std::nullopt;
}

int64_t Facts::gap(const Instr* low, const Instr* high, Point at) {
  low = strip(low);
  high = strip(high);
  if (low->isConst() && high->isConst()) return (low->imm < high->imm) - (low->imm > high->imm);
  int64_t most = -1;
  any(byLeft_, low, at, [&](const Relation& r) {
    if (r.right == high) most = std::max(most, std::min<int64_t>(r.offset, 1));
    return false;
  });
  bool change = low->op == Op::Phi && high->op == Op::Phi && low->block == high->block;
  if (most >= 0 || !change || outOfTime()) return most;
  Deeper deeper(depth_);
  int64_t least = 1;
  for (size_t i = 0; i < low->args.size() && least >= 0; ++i) {
    least = std::min(least, gap(low->args[i], high->args[i], edge(low, i)));
  }
  return least;
}

int64_t Facts::lowestSoFar(const Instr* value, Point at) {
  value = strip(value);
  if (value->isConst()) return value->imm;
  if (auto assumed = assumedLowest_.find(value); assumed != assumedLowest_.end()) {
    return assumed->second;
  }
  std::tuple question(value, at.block, at.index, at.next);
  if (auto known = known_.lowest.find(question); known != known_.lowest.end()) return known->second;
  return known_.lowest[question] = findLowest(value, at);
}

// Where the program can never get, what is known can contradict itself, and the lowest value can
// be above the highest one. So a sum of the lowest ones can overflow although that of the highest
// ones does not. Any answer is right there, but the sum still has to be calculated safely.
int64_t Facts::findLowest(const Instr* value, Point at) {
  int64_t best = isLength(value) ? 0 : kMin;
  if (outOfTime()) return best;
  Deeper deeper(depth_);

  any(byRight_, value, at, [&](const Relation& r) {  // left + offset <= value
    if (!r.left) {
      best = std::max(best, r.offset);
    } else {
      best = std::max(best, clampedAdd(lowestSoFar(r.left, at), r.offset));
    }
    return false;
  });
  if (auto between = middle(value, at)) return std::max(best, lowestSoFar(between->low, at));

  const auto& args = value->args;
  switch (value->op) {
    case Op::Add: {
      if (!args[1]->isConst()) {
        // A sum of two that are not negative is not negative if it cannot overflow.
        int64_t a = lowestSoFar(args[0], at), b = lowestSoFar(args[1], at), sum;
        if (a >= 0 && b >= 0 &&
            !__builtin_add_overflow(highestSoFar(args[0], at), highestSoFar(args[1], at), &sum)) {
          best = std::max(best, clampedAdd(a, b));
        }
        break;
      }
      int64_t by = args[1]->imm;
      int64_t from = lowestSoFar(args[0], at);
      if (from == kMin) break;
      if (by < 0 ? from >= kMin - by : highestSoFar(args[0], at) <= kMax - by) {
        best = std::max(best, clampedAdd(from, by));
      }
      break;
    }
    case Op::Sub: {
      int64_t least, most;
      if (!__builtin_sub_overflow(lowestSoFar(args[0], at), highestSoFar(args[1], at), &least) &&
          !__builtin_sub_overflow(highestSoFar(args[0], at), lowestSoFar(args[1], at), &most)) {
        best = std::max(best, least);
      }
      // If b <= a, then a - b is not negative, and it cannot wrap around if b is not negative.
      if (lowestSoFar(args[1], at) < 0) break;
      for (int64_t gap : {1, 0}) {
        if (best < gap && isLess(args[1], gap - 1, args[0], at)) best = gap;
      }
      break;
    }
    case Op::Mul: {
      int64_t a = lowestSoFar(args[0], at), b = lowestSoFar(args[1], at), product;
      if (a < 0 || b < 0) break;
      if (!__builtin_mul_overflow(highestSoFar(args[0], at), highestSoFar(args[1], at), &product) &&
          !__builtin_mul_overflow(a, b, &product)) {
        best = std::max(best, product);
      }
      break;
    }
    case Op::Div:
      if (args[1]->isConst() && args[1]->imm > 0 && lowestSoFar(args[0], at) >= 0) {
        best = std::max(best, lowestSoFar(args[0], at) / args[1]->imm);
      }
      break;
    case Op::StringByte:
    case Op::EnumNumber: best = 0; break;
    case Op::ItemGet:
      if (value->type->itemKind() == ItemKind::Byte) best = 0;
      break;
    case Op::And:
      // Neither has a sign bit, or one of them clears it.
      if (lowestSoFar(args[0], at) >= 0 || lowestSoFar(args[1], at) >= 0) {
        best = std::max<int64_t>(best, 0);
      }
      break;
    case Op::Shr:
      if (args[1]->isConst() && (args[1]->imm & 63) != 0) best = std::max<int64_t>(best, 0);
      break;
    case Op::Sar:
      if (lowestSoFar(args[0], at) >= 0) best = std::max<int64_t>(best, 0);
      break;
    case Op::Mod:
      // The result has the sign of the dividend.
      if (lowestSoFar(args[0], at) >= 0) {
        best = std::max<int64_t>(best, 0);
      } else if (args[1]->isConst() && args[1]->imm > 0) {
        best = std::max(best, 1 - args[1]->imm);
      }
      break;
    case Op::Phi: {
      auto over = [&](bool back) {
        int64_t least = kMax;
        for (size_t i = 0; i < args.size(); ++i) {
          if (comesBack(value, i) != back) continue;
          least = std::min(least, lowestSoFar(args[i], edge(value, i)));
        }
        return least;
      };
      int64_t front = over(false);
      if (front <= best) break;
      // Suppose that no round goes below the first one. If that keeps the next round from
      // doing so, it is true.
      auto suppose = [&](int64_t least) {
        assumedLowest_[value] = least;
        return over(true);
      };
      int64_t back = assuming([&] { return suppose(front); });
      if (back < front) back = assuming([&] { return suppose(kMin); });  // so suppose nothing
      assumedLowest_.erase(value);
      best = std::max(best, std::min(front, back));
      break;
    }
    default: break;
  }
  return best;
}

int64_t Facts::highestSoFar(const Instr* value, Point at) {
  value = strip(value);
  if (value->isConst()) return value->imm;
  if (auto assumed = assumedHighest_.find(value); assumed != assumedHighest_.end()) {
    return assumed->second;
  }
  std::tuple question(value, at.block, at.index, at.next);
  auto known = known_.highest.find(question);
  if (known != known_.highest.end()) return known->second;
  return known_.highest[question] = findHighest(value, at);
}

int64_t Facts::findHighest(const Instr* value, Point at) {
  int64_t best = isLength(value) ? kLongest : kMax;
  if (outOfTime()) return best;
  Deeper deeper(depth_);

  any(byLeft_, value, at, [&](const Relation& r) {  // value + offset <= right
    if (!r.right) {
      best = std::min(best, -r.offset);
    } else if (r.right->isConst()) {
      best = std::min(best, clampedAdd(r.right->imm, -r.offset));
    } else if (isLength(r.right)) {
      best = std::min(best, kLongest - r.offset);
    } else if (r.offset > 0) {
      best = std::min(best, kMax - r.offset);  // less than anything means not the largest
    }
    return false;
  });
  if (auto between = middle(value, at)) {
    return std::min(best, clampedAdd(highestSoFar(between->high, at), -between->gap));
  }

  const auto& args = value->args;
  switch (value->op) {
    case Op::Add: {
      int64_t a = highestSoFar(args[0], at), b = highestSoFar(args[1], at), sum;
      if (__builtin_add_overflow(a, b, &sum) || sum >= best) break;
      // It must not wrap around at the other end either.
      a = lowestSoFar(args[0], at), b = lowestSoFar(args[1], at);
      if (!__builtin_add_overflow(a, b, &a)) best = sum;
      break;
    }
    case Op::Sub: {
      int64_t least, most;
      if (!__builtin_sub_overflow(lowestSoFar(args[0], at), highestSoFar(args[1], at), &least) &&
          !__builtin_sub_overflow(highestSoFar(args[0], at), lowestSoFar(args[1], at), &most)) {
        best = std::min(best, most);
      }
      break;
    }
    case Op::Mul: {
      int64_t a = highestSoFar(args[0], at), b = highestSoFar(args[1], at), product;
      if (__builtin_mul_overflow(a, b, &product) || product >= best) break;
      if (lowestSoFar(args[0], at) >= 0 && lowestSoFar(args[1], at) >= 0) best = product;
      break;
    }
    case Op::Sar:
      if (!args[1]->isConst()) break;
      best = std::min(best, highestSoFar(args[0], at) >> (args[1]->imm & 63));
      break;
    case Op::Div:
      if (args[1]->isConst() && args[1]->imm > 0 && lowestSoFar(args[0], at) >= 0) {
        best = std::min(best, highestSoFar(args[0], at) / args[1]->imm);
      }
      break;
    case Op::StringByte: best = 255; break;
    case Op::ItemGet:
      if (value->type->itemKind() == ItemKind::Byte) best = 255;
      break;
    case Op::And:
      for (const Instr* mask : args) {
        if (mask->isConst() && mask->imm >= 0) best = std::min(best, mask->imm);
      }
      break;
    case Op::Mod:
      if (args[1]->isConst() && args[1]->imm > 0) best = std::min(best, args[1]->imm - 1);
      break;
    case Op::Phi: {  // as above
      auto over = [&](bool back) {
        int64_t most = kMin;
        for (size_t i = 0; i < args.size(); ++i) {
          if (comesBack(value, i) != back) continue;
          most = std::max(most, highestSoFar(args[i], edge(value, i)));
        }
        return most;
      };
      int64_t front = over(false);
      if (front >= best) break;
      auto suppose = [&](int64_t most) {
        assumedHighest_[value] = most;
        return over(true);
      };
      int64_t back = assuming([&] { return suppose(front); });
      if (back > front) back = assuming([&] { return suppose(kMax); });
      assumedHighest_.erase(value);
      best = std::min(best, std::max(front, back));
      break;
    }
    default: break;
  }
  return best;
}

// Whether `value` = m + a constant, and that does not wrap around.
bool Facts::isExactSum(const Instr* value, Point at) {
  if (value->op != Op::Add || !value->args[1]->isConst()) return false;
  int64_t by = value->args[1]->imm;
  if (by < 0) return lowestSoFar(value->args[0], at) >= kMin - by;
  // The length would be negative if it had.
  if (value == length_ && by <= kLongest) return true;
  return highestSoFar(value->args[0], at) <= kMax - by;
}

// `value` is a phi. The limit stays the same, or is a phi of the same block, so that both
// change at the same moment.
bool Facts::isLessInEveryRound(const Instr* value, int64_t offset, const Instr* limit) {
  bool changesToo = limit->op == Op::Phi && limit->block == value->block;
  goals_.push_back({value, limit, offset});
  bool proved = assuming([&] {
    for (size_t i = 0; i < value->args.size(); ++i) {
      const Instr* next = changesToo ? limit->args[i] : limit;
      if (!isLess(value->args[i], offset, next, edge(value, i))) return false;
    }
    return true;
  });
  goals_.pop_back();
  return proved;
}

bool Facts::isLess(const Instr* value, int64_t offset, const Instr* limit, Point at) {
  value = strip(value);
  limit = strip(limit);
  if (value == limit) return offset < 0;
  if (value->isConst() && limit->isConst()) return clampedAdd(value->imm, offset) < limit->imm;

  // Around a loop and back: it is enough if the value has not grown since then.
  for (const Goal& goal : goals_) {
    if (goal.value == value && goal.limit == limit) return offset <= goal.offset;
  }
  if (outOfTime()) return false;
  Deeper deeper(depth_);

  // What can be answered at once comes first. The limits below can take very many steps.
  if (any(byLeft_, value, at,
          [&](const Relation& r) { return r.right == limit && offset < r.offset; })) {
    return true;
  }
  bool changeTogether = value->op == Op::Phi && limit->op == Op::Phi &&
                        value->block == limit->block;
  if (changeTogether && isLessInEveryRound(value, offset, limit)) return true;
  // x % n < n for every positive n.
  if (value->op == Op::Mod && strip(value->args[1]) == limit && offset <= 0) {
    return lowestSoFar(limit, at) >= 0;
  }
  if (auto between = middle(value, at)) {
    return isLess(between->high, clampedAdd(offset, -between->gap), limit, at);
  }

  int64_t rest;
  if (isExactSum(limit, at) && !__builtin_sub_overflow(offset, limit->args[1]->imm, &rest)) {
    return isLess(value, rest, limit->args[0], at);
  }

  int64_t top = highestSoFar(value, at);
  bool fits = top <= kMax - std::max<int64_t>(offset, 0);
  if (fits && clampedAdd(top, offset) < lowestSoFar(limit, at)) return true;

  // Something between the two: value + r.offset <= r.right, so it is enough if
  // r.right + (offset - r.offset) < limit.
  if (any(byLeft_, value, at, [&](const Relation& r) {
        return r.right && r.right != limit && offset <= r.offset &&
               isLess(r.right, clampedAdd(offset, -r.offset), limit, at);
      })) {
    return true;
  }

  switch (value->op) {
    case Op::Add:
      return isExactSum(value, at) &&
             !__builtin_add_overflow(offset, value->args[1]->imm, &rest) &&
             isLess(value->args[0], rest, limit, at);
    case Op::Sub: {
      // Taking away something that is not negative makes it no larger. The first operand
      // must be so large that the result does not wrap around.
      int64_t by = lowestSoFar(value->args[1], at);
      return by >= 0 && lowestSoFar(value->args[0], at) >= -1 &&
             isLess(value->args[0], clampedAdd(offset, -by), limit, at);
    }
    case Op::Div:
      // Dividing something that is not negative makes it no larger.
      return value->args[1]->isConst() && value->args[1]->imm > 0 &&
             lowestSoFar(value->args[0], at) >= 0 && isLess(value->args[0], offset, limit, at);
    case Op::Phi: {
      // Otherwise the limit itself could change from round to round.
      bool isFixed = limit->isConst() || (limit->block != value->block &&
                                          dominators_.dominates(limit->block, value->block));
      return isFixed && isLessInEveryRound(value, offset, limit);
    }
    default: return false;
  }
}

}  // namespace loonie::opt
