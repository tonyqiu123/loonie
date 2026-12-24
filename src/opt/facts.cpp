#include "opt/facts.h"

#include <algorithm>
#include <limits>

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

bool Facts::outOfTime() { return depth_ > kMaxDepth || ++steps_ > kMaxSteps; }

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
  steps_ = 0;
  return lowestSoFar(value, at);
}

int64_t Facts::highest(const Instr* value, Point at) {
  steps_ = 0;
  return highestSoFar(value, at);
}

bool Facts::isLess(const Instr* value, const Instr* length, Point at) {
  steps_ = 0;
  length_ = strip(length);
  return isLess(value, 0, length, at);
}

int64_t Facts::lowestSoFar(const Instr* value, Point at) {
  value = strip(value);
  if (value->isConst()) return value->imm;
  if (auto assumed = assumedLowest_.find(value); assumed != assumedLowest_.end()) {
    return assumed->second;
  }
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

  const auto& args = value->args;
  switch (value->op) {
    case Op::Add: {
      if (!args[1]->isConst()) {
        // A sum of two that are not negative is not negative if it cannot overflow.
        int64_t a = lowestSoFar(args[0], at), b = lowestSoFar(args[1], at);
        if (a >= 0 && b >= 0 && highestSoFar(args[0], at) <= kMax - highestSoFar(args[1], at)) {
          best = std::max(best, a + b);
        }
        break;
      }
      int64_t by = args[1]->imm;
      int64_t from = lowestSoFar(args[0], at);
      if (from == kMin) break;
      if (by < 0 ? from >= kMin - by : highestSoFar(args[0], at) <= kMax - by) {
        best = std::max(best, from + by);
      }
      break;
    }
    case Op::Mul: {
      int64_t a = lowestSoFar(args[0], at), b = lowestSoFar(args[1], at), product;
      if (a < 0 || b < 0) break;
      if (!__builtin_mul_overflow(highestSoFar(args[0], at), highestSoFar(args[1], at), &product)) {
        best = std::max(best, a * b);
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
      assumedLowest_[value] = front;
      int64_t back = over(true);
      if (back < front) {
        assumedLowest_[value] = kMin;  // so suppose nothing
        back = over(true);
      }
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
      assumedHighest_[value] = front;
      int64_t back = over(true);
      if (back > front) {
        assumedHighest_[value] = kMax;
        back = over(true);
      }
      assumedHighest_.erase(value);
      best = std::min(best, std::max(front, back));
      break;
    }
    default: break;
  }
  return best;
}

bool Facts::isLess(const Instr* value, int64_t offset, const Instr* limit, Point at) {
  value = strip(value);
  limit = strip(limit);
  if (value == limit) return offset < 0 && lowestSoFar(value, at) >= kMin - offset;
  if (value->isConst() && limit->isConst()) return clampedAdd(value->imm, offset) < limit->imm;

  // Around a loop and back: it is enough if the value has not grown since then.
  for (const Goal& goal : goals_) {
    if (goal.value == value && goal.limit == limit) return offset <= goal.offset;
  }
  if (outOfTime()) return false;
  Deeper deeper(depth_);

  int64_t top = highestSoFar(value, at);
  bool fits = top <= kMax - std::max<int64_t>(offset, 0);
  if (fits && top + offset < lowestSoFar(limit, at)) return true;

  // Something between the two: value + r.offset <= r.right, so it is enough if
  // r.right + (offset - r.offset) < limit.
  if (any(byLeft_, value, at, [&](const Relation& r) {
        if (!r.right) return false;
        if (r.right == limit) return offset < r.offset;
        return offset <= r.offset && isLess(r.right, offset - r.offset, limit, at);
      })) {
    return true;
  }

  // limit = m + by. A length is not negative, so the sum has not wrapped around.
  if (limit == length_ && limit->op == Op::Add && limit->args[1]->isConst()) {
    int64_t by = limit->args[1]->imm;
    if (by > 0 && by <= kLongest &&
        isLess(value, clampedAdd(offset, -by), limit->args[0], at)) {
      return true;
    }
  }

  switch (value->op) {
    case Op::Add: {
      if (!value->args[1]->isConst()) return false;
      int64_t by = value->args[1]->imm;
      bool wraps = by < 0 ? lowestSoFar(value->args[0], at) < kMin - by
                          : highestSoFar(value->args[0], at) > kMax - by;
      return !wraps && isLess(value->args[0], clampedAdd(offset, by), limit, at);
    }
    case Op::Mod: {
      // x % n < n for every positive n.
      const Instr* divisor = strip(value->args[1]);
      return divisor == limit && offset <= 0 && lowestSoFar(limit, at) >= 0;
    }
    case Op::Div:
      // Dividing something that is not negative makes it no larger.
      return value->args[1]->isConst() && value->args[1]->imm > 0 &&
             lowestSoFar(value->args[0], at) >= 0 && isLess(value->args[0], offset, limit, at);
    case Op::Phi: {
      // Otherwise the limit itself could change from round to round.
      bool isFixed = limit->isConst() || (limit->block != value->block &&
                                          dominators_.dominates(limit->block, value->block));
      if (!isFixed) return false;
      goals_.push_back({value, limit, offset});
      bool proved = true;
      for (size_t i = 0; i < value->args.size() && proved; ++i) {
        proved = isLess(value->args[i], offset, limit, edge(value, i));
      }
      goals_.pop_back();
      return proved;
    }
    default: return false;
  }
}

}  // namespace loonie::opt
