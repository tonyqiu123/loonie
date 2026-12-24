#include "opt/pairs.h"

#include <algorithm>
#include <map>
#include <set>
#include <vector>

#include "ir/dominators.h"

namespace loonie::opt {
namespace {

using ir::Block;
using ir::Instr;
using ir::Op;
using ir::Ty;

constexpr int kWorthIt = 2;   // instructions that a plan has to save
constexpr int kDeepest = 50;  // operands of operands

bool isStoreOfFloat(const Instr& instr) {
  return instr.op == Op::FieldSet && instr.args[1]->ty == Ty::F64;
}

// Two fields of one object, the second right behind the first.
bool areNeighbours(const Instr& first, const Instr& second) {
  return first.type == second.type && first.args[0] == second.args[0] &&
         first.imm + 1 == second.imm;
}

// Whether `instr` can be in the way of `access`, the load or the store of a float in a field.
bool isInTheWay(const Instr& instr, const Instr& access) {
  if (instr.has(ir::kCall | ir::kAlloc)) return true;
  bool isStore = instr.op == Op::FieldSet;
  if (!isStore && instr.op != Op::FieldGet) return false;
  if (!isStore && access.op == Op::FieldGet) return false;
  bool isPair = (isStore ? instr.args[1]->ty : instr.ty) == Ty::F64x2;
  return instr.type == access.type && instr.imm <= access.imm && access.imm <= instr.imm + isPair;
}

// Two instructions, or two values, that become one.
struct Couple {
  Instr* first;
  Instr* second;
  auto operator<=>(const Couple&) const = default;
};

class Pairing {
 public:
  explicit Pairing(ir::Function& function) : function_(function), dominators_(function) {}

  void run() {
    findOrder();
    for (const auto& block : function_.blocks) {
      stores_.clear();
      for (Instr* instr : std::vector(block->instrs)) {
        if (instr->op == Op::FAdd && instr->ty == Ty::F64) joinSum(instr);
        if (instr->has(ir::kCall | ir::kAlloc)) stores_.clear();
        if (isStoreOfFloat(*instr)) joinStore(instr);
      }
    }
    if (!pairs_.empty()) replaceUses();
  }

 private:
  // --- Looking for work ---

  // `instr` adds two numbers that come from the same calculation.
  void joinSum(Instr* instr) {
    Couple parts{instr->args[0], instr->args[1]};
    plan_.clear();
    if (isTaken(instr) || !canJoin(parts)) return;
    plan(parts);
    if (savedBy({instr}) < kWorthIt) return;
    carryOut();
    sums_[instr] = insert(instr, Op::AddHalves, Ty::F64, {pairs_.at(parts)});
  }

  // The store may belong to one of those before it.
  void joinStore(Instr* store) {
    for (Instr* earlier : stores_) {
      Couple both{earlier, store};
      if (!areNeighbours(*earlier, *store)) std::swap(both.first, both.second);
      if (!areNeighbours(*both.first, *both.second) || !isFree(earlier, store, *earlier)) continue;
      Couple values{both.first->args[1], both.second->args[1]};
      plan_.clear();
      plan(values);
      if (savedBy({earlier, store}) + 1 < kWorthIt) continue;
      carryOut();
      Instr* pair = insert(store, Op::FieldSet, Ty::Void, {store->args[0], pairs_.at(values)});
      pair->imm = both.first->imm;
      pair->type = store->type;
      std::erase(stores_, earlier);
      std::erase(earlier->block->instrs, earlier);
      std::erase(store->block->instrs, store);
      return;
    }
    stores_.push_back(store);
  }

  // --- Planning ---

  // Writes down what it takes to get both values into one register, operands first.
  void plan(Couple values, int depth = 0) {
    if (pairs_.contains(values) || isPlanned(values)) return;
    bool isJoined = depth < kDeepest && canJoin(values);
    if (isJoined && values.first->op != Op::FieldGet) {
      for (size_t i = 0; i < values.first->args.size(); ++i) {
        plan({values.first->args[i], values.second->args[i]}, depth + 1);
      }
    }
    plan_.push_back({values, isJoined});
  }

  bool isPlanned(Couple values) const {
    return std::ranges::find(plan_, values, &Step::values) != plan_.end();
  }

  bool isPlanned(const Instr* instr) const {
    return std::ranges::any_of(plan_, [&](const Step& step) {
      return step.isJoined && (step.values.first == instr || step.values.second == instr);
    });
  }

  // Whether one instruction can do the work of these two.
  bool canJoin(Couple values) const {
    auto [first, second] = values;
    if (first == second || first->op != second->op || first->block != second->block) return false;
    if (first->ty != Ty::F64) return false;
    for (const Instr* instr : {first, second}) {
      if (isTaken(instr) || isPlanned(instr)) return false;
    }
    auto [earlier, later] = inOrder(values);
    switch (first->op) {
      case Op::FAdd:
      case Op::FSub:
      case Op::FMul:
      case Op::FDiv:
      case Op::FNeg:
      case Op::FSqrt: return !needs(later, earlier);
      // Both fields are read where the first of the two was.
      case Op::FieldGet: return areNeighbours(*first, *second) && isFree(earlier, later, *later);
      default: return false;
    }
  }

  // How many instructions the plan saves. `ends` are those that it is made for.
  int savedBy(std::vector<const Instr*> ends) const {
    auto isInside = [&](const Instr* user) {
      return isTaken(user) || isPlanned(user) || std::ranges::count(ends, user);
    };
    int saved = 0;
    for (const Step& step : plan_) {
      auto [first, second] = step.values;
      if (!step.isJoined) {
        saved -= first == second ? 1 : 2;
        continue;
      }
      // Others may still need one half on its own. The first one is ready to use.
      saved += std::ranges::all_of(users_[second->id], isInside);
    }
    return saved;
  }

  // Whether `instr` depends on `other`, which comes before it in the same block.
  bool needs(const Instr* instr, const Instr* other) const {
    std::vector<const Instr*> work = {instr};
    std::set<const Instr*> seen;
    while (!work.empty()) {
      const Instr* next = work.back();
      work.pop_back();
      if (next == other) return true;
      bool isBetween = next->block == other->block && order_[next->id] > order_[other->id];
      if (isBetween && seen.insert(next).second) {
        work.insert(work.end(), next->args.begin(), next->args.end());
      }
    }
    return false;
  }

  // Whether `access` can move from one of these places to the other.
  bool isFree(const Instr* from, const Instr* to, const Instr& access) const {
    const auto& instrs = from->block->instrs;
    auto begin = std::ranges::find(instrs, from) + 1;
    return std::none_of(begin, std::ranges::find(instrs, to),
                        [&](const Instr* instr) { return isInTheWay(*instr, access); });
  }

  bool isTaken(const Instr* instr) const {
    return halves_.contains(instr) || sums_.contains(instr);
  }

  // --- Changing the code ---

  // The old instructions stay where they are. If nobody needs them any more, they are
  // dead code.
  void carryOut() {
    for (const Step& step : plan_) {
      auto [earlier, later] = inOrder(step.values);
      auto [first, second] = step.values;
      Instr* pair;
      if (!step.isJoined) {
        pair = function_.create(Op::Pair, Ty::F64x2, {first, second}, 0, later->loc);
        insertBehind(later, pair);
      } else if (first->op == Op::FieldGet) {
        pair = insert(earlier, Op::FieldGet, Ty::F64x2, {first->args[0]});
        pair->imm = first->imm;
        pair->type = first->type;
      } else {
        std::vector<Instr*> args;
        for (size_t i = 0; i < first->args.size(); ++i) {
          args.push_back(pairs_.at({first->args[i], second->args[i]}));
        }
        pair = insert(later, first->op, Ty::F64x2, std::move(args));
      }
      pairs_[step.values] = pair;
      if (step.isJoined) {
        halves_[first] = {pair, 0};
        halves_[second] = {pair, 1};
      }
    }
  }

  // Creates an instruction in front of `at`.
  Instr* insert(Instr* at, Op op, Ty ty, std::vector<Instr*> args) {
    Instr* instr = function_.create(op, ty, std::move(args), 0, at->loc);
    instr->inlinedAt = at->inlinedAt;
    instr->block = at->block;
    at->block->instrs.insert(std::ranges::find(at->block->instrs, at), instr);
    return instr;
  }

  void insertBehind(Instr* at, Instr* instr) {
    auto& instrs = at->block->instrs;
    auto place = std::ranges::find(instrs, at) + 1;
    while ((*place)->op == Op::Phi) ++place;
    instr->inlinedAt = at->inlinedAt;
    instr->block = at->block;
    instrs.insert(place, instr);
  }

  // Whoever still wants a single value takes it out of the pair, if the pair comes first.
  void replaceUses() {
    findOrder();
    std::map<const Instr*, Instr*> singles;
    auto single = [&](const Instr* old) {
      auto [found, isNew] = singles.try_emplace(old, nullptr);
      if (isNew) {
        auto [pair, half] = halves_.at(old);
        found->second = function_.create(Op::Half, Ty::F64, {pair}, half, old->loc);
        insertBehind(pair, found->second);
      }
      return found->second;
    };
    for (const auto& block : function_.blocks) {
      for (Instr* user : std::vector(block->instrs)) {
        for (size_t i = 0; i < user->args.size(); ++i) {
          Instr* arg = user->args[i];
          if (auto sum = sums_.find(arg); sum != sums_.end()) {
            user->args[i] = sum->second;
          } else if (halves_.contains(arg)) {
            const Instr* pair = halves_.at(arg).pair;
            bool comesFirst = user->op == Op::Phi || pair->block != user->block ||
                              order_[pair->id] < order_[user->id];
            if (comesFirst) user->args[i] = single(arg);
          }
        }
      }
    }
  }

  // --- The order of the instructions ---

  void findOrder() {
    order_.assign(function_.instrCount(), 0);
    users_.assign(function_.instrCount(), {});
    int position = 0;
    for (const auto& block : function_.blocks) {
      for (Instr* instr : block->instrs) {
        order_[instr->id] = position++;
        for (const Instr* arg : instr->args) users_[arg->id].push_back(instr);
      }
    }
  }

  // The one that is known first comes first. Both are known at the same place.
  Couple inOrder(Couple values) const {
    auto [a, b] = values;
    bool isInOrder = a->block == b->block ? order_[a->id] <= order_[b->id]
                                          : dominators_.dominates(a->block, b->block);
    return isInOrder ? values : Couple{b, a};
  }

  struct Step {
    Couple values;
    bool isJoined;  // by one instruction. If not, the two are only put into one register
  };
  struct Half {
    Instr* pair;
    int half;
  };

  ir::Function& function_;
  ir::Dominators dominators_;
  std::vector<int> order_;                   // by instruction
  std::vector<std::vector<Instr*>> users_;  // by instruction
  std::vector<Instr*> stores_;              // of floats, that are still alone
  std::vector<Step> plan_;
  std::map<Couple, Instr*> pairs_;
  std::map<const Instr*, Half> halves_;  // the single values that are now part of a pair
  std::map<const Instr*, Instr*> sums_;  // the additions that now add two halves
};

}  // namespace

void pairFloats(ir::Function& function) {
  Pairing(function).run();
}

}  // namespace loonie::opt
