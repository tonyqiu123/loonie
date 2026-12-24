#include "opt/rotation.h"

#include <algorithm>
#include <iterator>
#include <unordered_map>
#include <unordered_set>
#include <utility>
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

// Whether the loop has its test at the top, and the test is short enough to be there twice.
bool hasTestAtTop(const ir::Loops& loops, const ir::Loop& loop) {
  const Block* header = loop.header;
  if (header->terminator()->op != Op::Branch) return false;
  auto isInside = [&](const Block* block) { return loops.contains(&loop, block); };
  if (std::ranges::count_if(header->succs, isInside) != 1) return false;
  int copied = 0;
  for (const Instr* instr : header->instrs) {
    if (instr->has(ir::kCall | ir::kAlloc)) return false;
    copied += instr->op != Op::Phi && !instr->isConst();
  }
  return copied <= kMostCopied;
}

// The blocks that jump back to the start of the loop.
std::vector<Block*> findLatches(const ir::Loops& loops, const ir::Loop& loop) {
  std::vector<Block*> latches;
  std::ranges::copy_if(loop.header->preds, std::back_inserter(latches),
                       [&](const Block* block) { return loops.contains(&loop, block); });
  return latches;
}

// Lets all of them meet in a new block, which is then the only one that jumps back.
void joinLatches(ir::Function& function, Block* header, const std::vector<Block*>& latches) {
  Block* joined = function.addBlock();
  std::vector<std::pair<Instr*, Instr*>> phis;  // of the header, and what it gets from here
  for (Instr* phi : header->instrs) {
    if (phi->op != Op::Phi) break;
    phis.emplace_back(phi, function.append(joined, Op::Phi, phi->ty, {}, 0, phi->loc));
  }
  function.append(joined, Op::Jump, ir::Ty::Void, {}, 0, header->terminator()->loc);
  for (Block* latch : latches) {
    size_t edge = edgeFrom(latch, header);
    std::unordered_map<const Instr*, Instr*> values;
    for (auto [phi, next] : phis) values[next] = phi->args[edge];
    ir::redirect(latch, header, joined, [&](const Instr* next) { return values.at(next); });
  }
  ir::connect(joined, header);
  for (auto [phi, next] : phis) phi->args.push_back(next);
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
  bool isJoined = false;
  {
    ir::Dominators dominators(function);
    ir::Loops loops(function, dominators);
    for (const auto& loop : loops.all()) {
      std::vector<Block*> latches = findLatches(loops, *loop);
      if (latches.size() < 2 || !hasTestAtTop(loops, *loop)) continue;
      joinLatches(function, loop->header, latches);
      isJoined = true;
    }
  }
  if (isJoined) function.removeUnreachable();  // puts the new blocks where they belong

  ir::Dominators dominators(function);
  ir::Loops loops(function, dominators);
  bool changed = false;
  for (const auto& loop : loops.all()) {
    std::vector<Block*> latches = findLatches(loops, *loop);
    if (latches.size() != 1 || latches[0]->succs.size() != 1) continue;
    if (!hasTestAtTop(loops, *loop)) continue;
    Rotation(function, loop->header, latches[0]).run();
    changed = true;
  }
  if (!changed) return;
  function.removeUnreachable();
  promoteLocals(function);
}

}  // namespace loonie::opt
