#include "opt/rotation.h"

#include <algorithm>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "ir/loops.h"
#include "opt/mem2reg.h"

namespace loonie::opt {
namespace {

using ir::Block;
using ir::Instr;
using ir::Op;

constexpr int kMostCopied = 8;  // instructions of the test

size_t edgeFrom(const Block* pred, const Block* block) {
  return std::ranges::find(block->preds, pred) - block->preds.begin();
}

void insertBefore(Instr* at, Instr* instr) {
  auto& instrs = at->block->instrs;
  instr->block = at->block;
  instrs.insert(std::ranges::find(instrs, at), instr);
}

// The one block that jumps back to the start of the loop, or null if this is no loop with its
// test at the top.
Block* findLatch(const ir::Loops& loops, const ir::Loop& loop) {
  const Block* header = loop.header;
  if (header->terminator()->op != Op::Branch) return nullptr;
  auto isInside = [&](const Block* block) { return loops.contains(&loop, block); };
  if (std::ranges::count_if(header->succs, isInside) != 1) return nullptr;
  if (std::ranges::count_if(header->preds, isInside) != 1) return nullptr;
  Block* latch = *std::ranges::find_if(header->preds, isInside);
  if (latch->succs.size() != 1) return nullptr;
  int copied = 0;
  for (const Instr* instr : header->instrs) {
    if (instr->has(ir::kCall | ir::kAlloc)) return nullptr;
    copied += instr->op != Op::Phi && !instr->isConst();
  }
  return copied <= kMostCopied ? latch : nullptr;
}

class Rotation {
 public:
  Rotation(ir::Function& function, Block* header, Block* latch)
      : function_(function), header_(header), latch_(latch), end_(latch->terminator()) {}

  void run() {
    copyTest();
    // Everybody behind the header reads its values from variables now, because they come
    // from the first test or from the one at the end. mem2reg makes phis of them.
    for (const auto& block : function_.blocks) {
      if (block.get() == header_) continue;
      std::vector<Instr*> users = block->instrs;  // read() adds others to the block
      for (Instr* user : users) {
        if (copies_.contains(user)) continue;
        for (size_t arg = 0; arg < user->args.size(); ++arg) {
          if (!isFromHeader(user->args[arg])) continue;
          Instr* at = user;
          if (user->op == Op::Phi) {
            if (block->preds[arg] == header_) continue;
            at = block->preds[arg]->terminator();
          }
          user->args[arg] = read(user->args[arg], at);
        }
      }
    }
    jumpToEnds();
    for (auto [value, local] : locals_) set(local, value, header_->terminator());
  }

 private:
  // Constants are the same everywhere, and the header still comes first.
  bool isFromHeader(const Instr* value) const {
    return value->block == header_ && !value->isConst();
  }

  Instr* read(Instr* value, Instr* at) {
    auto [local, isNew] = locals_.try_emplace(value, static_cast<int64_t>(function_.locals.size()));
    if (isNew) function_.locals.push_back({"", value->ty});
    Instr* get = function_.create(Op::LocalGet, value->ty, {}, local->second, at->loc);
    insertBefore(at, get);
    return get;
  }

  void set(int64_t local, Instr* value, Instr* at) {
    insertBefore(at, function_.create(Op::LocalSet, ir::Ty::Void, {value}, local, at->loc));
  }

  // What `value` will be in the next round, for the code at the end of this one.
  Instr* next(Instr* value) const {
    auto found = next_.find(value);
    return found == next_.end() ? value : found->second;
  }

  void copyTest() {
    size_t back = edgeFrom(latch_, header_);
    for (Instr* instr : header_->instrs) {
      if (instr->op != Op::Phi) break;
      Instr* value = instr->args[back];
      // It can be a value of this round, as in `a, b = b, a`.
      next_[instr] = isFromHeader(value) ? read(value, end_) : value;
    }
    for (Instr* instr : header_->instrs) {
      if (instr->op == Op::Phi || instr->isConst()) continue;
      std::vector<Instr*> args;
      for (Instr* arg : instr->args) args.push_back(next(arg));
      Instr* copy = function_.create(instr->op, instr->ty, args, instr->imm, instr->loc);
      copy->type = instr->type;
      copy->inlinedAt = instr->inlinedAt;
      insertBefore(end_, copy);
      copies_.insert(copy);
      next_[instr] = copy;
    }
  }

  // Replaces the jump back by the copy of the branch, which stands in front of it.
  void jumpToEnds() {
    Instr* branch = next_.at(header_->terminator());
    for (auto [value, local] : locals_) set(local, next(value), branch);
    std::erase(latch_->instrs, end_);
    size_t back = edgeFrom(latch_, header_);
    for (Instr* instr : header_->instrs) {
      if (instr->op != Op::Phi) break;
      instr->args.erase(instr->args.begin() + back);
    }
    header_->preds.erase(header_->preds.begin() + back);
    latch_->succs.clear();
    for (Block* succ : header_->succs) {
      size_t edge = edgeFrom(header_, succ);
      for (Instr* phi : succ->instrs) {
        if (phi->op != Op::Phi) break;
        phi->args.push_back(next(phi->args[edge]));
      }
      connect(latch_, succ);
    }
  }

  ir::Function& function_;
  Block* header_;
  Block* latch_;
  Instr* end_;  // the jump back
  std::unordered_map<const Instr*, Instr*> next_;
  std::unordered_set<const Instr*> copies_;
  std::unordered_map<Instr*, int64_t> locals_;  // the variable for each value of the header
};

}  // namespace

void rotateLoops(ir::Function& function) {
  ir::Dominators dominators(function);
  ir::Loops loops(function, dominators);
  bool changed = false;
  for (const auto& loop : loops.all()) {
    Block* latch = findLatch(loops, *loop);
    if (!latch) continue;
    Rotation(function, loop->header, latch).run();
    changed = true;
  }
  if (!changed) return;
  function.removeUnreachable();
  promoteLocals(function);
}

}  // namespace loonie::opt
