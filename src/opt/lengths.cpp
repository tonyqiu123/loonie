#include "opt/lengths.h"

#include <algorithm>
#include <initializer_list>
#include <iterator>
#include <unordered_set>
#include <vector>

#include "ir/dominators.h"
#include "ir/loops.h"
#include "opt/cfg.h"
#include "opt/mem2reg.h"
#include "opt/nulls.h"
#include "runtime/abi.h"

namespace loonie::opt {
namespace {

using ir::Block;
using ir::Instr;
using ir::Loop;
using ir::Op;
using ir::Ty;

// Whether somebody else looks at arrays while this runs: another function, a printer, or the
// garbage collector, which goes through all items.
bool looksAtArrays(const Instr& instr) {
  if (instr.has(ir::kAlloc) || instr.op == Op::Call || instr.op == Op::CallClosure) return true;
  if (instr.op != Op::Runtime) return false;
  const runtime::FnInfo& fn = runtime::info(static_cast<runtime::Fn>(instr.imm));
  return fn.mayCollect() || fn.params.find('v') != fn.params.npos;
}

bool isNewArray(const Instr& instr) {
  if (instr.op == Op::NewArray) return true;
  if (instr.op != Op::Runtime) return false;
  auto fn = static_cast<runtime::Fn>(instr.imm);
  return fn == runtime::Fn::FilledArray || fn == runtime::Fn::SliceArray;
}

// Whether nobody can find the array through what `user` does with it.
bool keepsItSecret(const Instr& user, const Instr& array) {
  switch (user.op) {
    case Op::ArrayLen:
    case Op::ArrayCapacity:
    case Op::ArrayData:
    case Op::ArraySetLen:
    case Op::ItemGet: return true;
    case Op::ItemSet: return user.args[3] != &array;
    case Op::Runtime: return static_cast<runtime::Fn>(user.imm) == runtime::Fn::GrowArray;
    default: return false;
  }
}

class Keeper {
 public:
  explicit Keeper(ir::Function& function)
      : function_(function),
        dominators_(function),
        loops_(function, dominators_),
        nulls_(function, dominators_),
        users_(function.instrCount()) {
    for (const auto& block : function.blocks) {
      for (const Instr* instr : block->instrs) {
        for (const Instr* arg : instr->args) users_[arg->id].push_back(instr);
      }
    }
  }

  // Returns whether it has changed anything.
  bool run() {
    std::vector<const Loop*> changed;
    // The outer loops first: then the length can stay in a register through all inner ones.
    for (auto loop = loops_.all().rbegin(); loop != loops_.all().rend(); ++loop) {
      bool isInside = std::ranges::any_of(changed, [&](const Loop* outer) {
        return loops_.contains(outer, (*loop)->header);
      });
      if (isInside || isOftenLookedAt(**loop)) continue;
      std::vector<Kept> kept = findChanged(**loop);
      if (kept.empty()) continue;
      findOthers(**loop, kept);
      keep(**loop, kept);
      changed.push_back(loop->get());
    }
    return !changed.empty();
  }

 private:
  Block* preheaderOf(const Loop& loop) const {
    return *std::ranges::find_if(loop.header->preds, [&](const Block* pred) {
      return !loops_.contains(&loop, pred);
    });
  }

  // An array whose length is in a variable while the loop runs.
  struct Kept {
    Instr* array;
    int64_t variable;
    const Instr* like;  // new instructions belong to the same place in the source
    bool isChanged;     // by the loop
  };

  static bool contains(const std::vector<Kept>& kept, const Instr* array) {
    return std::ranges::find(kept, array, &Kept::array) != kept.end();
  }

  // Then the lengths would have to go back into memory in most rounds.
  static bool isOftenLookedAt(const Loop& loop) {
    return std::ranges::any_of(loop.blocks, [](const Block* block) {
      return !block->isRare && std::ranges::any_of(block->instrs, [](const Instr* instr) {
        return looksAtArrays(*instr);
      });
    });
  }

  // The arrays that the loop pushes to or pops from, if it has no other name for them.
  std::vector<Kept> findChanged(const Loop& loop) {
    std::vector<Kept> changed;
    for (const Instr* instr : lengthsIn(loop, {Op::ArraySetLen})) {
      const Instr& array = *instr->args[0];
      if (!isThereBefore(loop, array) || contains(changed, &array)) continue;
      if (isAlone(array, loop, {Op::ArrayLen, Op::ArraySetLen})) add(changed, *instr, true);
    }
    return changed;
  }

  // The arrays that the loop only asks for their length. That stays the same if it is none of
  // those that change.
  void findOthers(const Loop& loop, std::vector<Kept>& kept) {
    std::vector<const Instr*> changes = lengthsIn(loop, {Op::ArraySetLen});
    for (const Instr* instr : lengthsIn(loop, {Op::ArrayLen})) {
      const Instr& array = *instr->args[0];
      if (!isThereBefore(loop, array) || contains(kept, &array)) continue;
      bool isChanged = std::ranges::any_of(changes, [&](const Instr* change) {
        return change->args[0] == &array;
      });
      if (!isChanged && isAlone(array, loop, {Op::ArraySetLen})) add(kept, *instr, false);
    }
  }

  static std::vector<const Instr*> lengthsIn(const Loop& loop, std::initializer_list<Op> ops) {
    std::vector<const Instr*> found;
    for (const Block* block : loop.blocks) {
      std::ranges::copy_if(block->instrs, std::back_inserter(found), [&](const Instr* instr) {
        return std::ranges::find(ops, instr->op) != ops.end();
      });
    }
    return found;
  }

  void add(std::vector<Kept>& kept, const Instr& like, bool isChanged) {
    kept.push_back({like.args[0], static_cast<int64_t>(function_.locals.size()), &like, isChanged});
    function_.locals.push_back({"", Ty::I64});
  }

  bool isThereBefore(const Loop& loop, const Instr& array) const {
    return !loops_.contains(&loop, array.block) && !nulls_.canBeNull(&array, preheaderOf(loop));
  }

  // Whether the loop has none of these instructions for another name of the array.
  bool isAlone(const Instr& array, const Loop& loop, std::initializer_list<Op> ops) const {
    return std::ranges::all_of(lengthsIn(loop, ops), [&](const Instr* instr) {
      const Instr& other = *instr->args[0];
      return &other == &array || isUnknownTo(array, other, loop) ||
             isUnknownTo(other, array, loop);
    });
  }

  // Whether `array` was made here, and `other` is not a second name for it.
  bool isUnknownTo(const Instr& array, const Instr& other, const Loop& loop) const {
    if (!isNewArray(array)) return false;
    return isNewArray(other) || isBefore(other, array) || isSecret(array, loop);
  }

  bool isBefore(const Instr& a, const Instr& b) const {
    if (a.block != b.block) return dominators_.dominates(a.block, b.block);
    const std::vector<Instr*>& instrs = a.block->instrs;
    return std::ranges::find(instrs, &a) < std::ranges::find(instrs, &b);
  }

  // Whether nobody has stored a new array anywhere before the loop ends.
  bool isSecret(const Instr& array, const Loop& loop) const {
    // The blocks from which control can get to the loop without making the next such array.
    std::unordered_set<const Block*> before = {loop.header};
    std::vector<const Block*> left = {loop.header};
    while (!left.empty()) {
      const Block* block = left.back();
      left.pop_back();
      if (block == array.block) continue;
      for (const Block* pred : block->preds) {
        if (before.insert(pred).second) left.push_back(pred);
      }
    }
    return std::ranges::all_of(users_[array.id], [&](const Instr* user) {
      return keepsItSecret(*user, array) || !before.contains(user->block);
    });
  }

  void keep(const Loop& loop, const std::vector<Kept>& kept) {
    Block* before = preheaderOf(loop);
    std::vector<Instr*> loads = load(kept, before);
    before->instrs.insert(before->instrs.end() - 1, loads.begin(), loads.end());
    for (Block* block : loop.blocks) {
      std::vector<Instr*> old = std::move(block->instrs);
      block->instrs.clear();
      for (Instr* instr : old) {
        bool looks = looksAtArrays(*instr);
        if (looks) append(block, store(kept, block));
        block->instrs.push_back(instr);
        // The functions of the runtime change no length.
        if (looks && instr->op != Op::Runtime) append(block, load(kept, block));
        for (const Kept& length : kept) useVariable(*instr, length);
      }
    }
    for (Block* block : loop.blocks) {
      for (Block* next : std::vector(block->succs)) {
        if (!loops_.contains(&loop, next)) storeBetween(loop, block, next, kept);
      }
    }
  }

  static void useVariable(Instr& instr, const Kept& length) {
    if (instr.args.empty() || instr.args[0] != length.array) return;
    if (instr.op == Op::ArrayLen) {
      instr.op = Op::LocalGet;
      instr.args.clear();
    } else if (instr.op == Op::ArraySetLen) {
      instr.op = Op::LocalSet;
      instr.args.erase(instr.args.begin());
    } else {
      return;
    }
    instr.imm = length.variable;
  }

  void storeBetween(const Loop& loop, Block* from, Block* to, const std::vector<Kept>& kept) {
    bool isBehind = std::ranges::all_of(to->preds, [&](const Block* pred) {
      return loops_.contains(&loop, pred);
    });
    if (isBehind) {  // then once is enough, however many ways lead there
      if (!stored_.insert(to).second) return;
      auto start = std::ranges::find_if(to->instrs, [](const Instr* instr) {
        return instr->op != Op::Phi;
      });
      std::vector<Instr*> stores = store(kept, to);
      to->instrs.insert(start, stores.begin(), stores.end());
      return;
    }
    Block* between = splitEdge(function_, from, to);
    std::vector<Instr*> stores = store(kept, between);
    between->instrs.insert(between->instrs.begin(), stores.begin(), stores.end());
  }

  std::vector<Instr*> load(const std::vector<Kept>& kept, Block* block) {
    std::vector<Instr*> out;
    for (const Kept& length : kept) {
      out.push_back(create(block, Op::ArrayLen, Ty::I64, {length.array}, 0, length));
      out.push_back(create(block, Op::LocalSet, Ty::Void, {out.back()}, length.variable, length));
    }
    return out;
  }
  std::vector<Instr*> store(const std::vector<Kept>& kept, Block* block) {
    std::vector<Instr*> out;
    for (const Kept& length : kept) {
      if (!length.isChanged) continue;
      out.push_back(create(block, Op::LocalGet, Ty::I64, {}, length.variable, length));
      out.push_back(create(block, Op::ArraySetLen, Ty::Void, {length.array, out.back()}, 0, length));
    }
    return out;
  }
  Instr* create(Block* block, Op op, Ty ty, std::vector<Instr*> args, int64_t imm,
                const Kept& length) {
    Instr* instr = function_.create(op, ty, std::move(args), imm, length.like->loc);
    instr->inlinedAt = length.like->inlinedAt;
    instr->block = block;
    return instr;
  }
  static void append(Block* block, const std::vector<Instr*>& instrs) {
    block->instrs.insert(block->instrs.end(), instrs.begin(), instrs.end());
  }

  ir::Function& function_;
  ir::Dominators dominators_;
  ir::Loops loops_;
  Nulls nulls_;
  std::vector<std::vector<const Instr*>> users_;  // by Instr::id
  std::unordered_set<const Block*> stored_;        // blocks behind a loop that set the lengths
};

}  // namespace

void keepLengths(ir::Function& function) {
  addPreheaders(function);
  if (!Keeper(function).run()) return;
  function.removeUnreachable();
  promoteLocals(function);
}

}  // namespace loonie::opt
