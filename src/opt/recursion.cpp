#include "opt/recursion.h"

#include <algorithm>
#include <optional>

#include "opt/rewrite.h"

namespace loonie::opt {
namespace {

using ir::Block;
using ir::Instr;
using ir::Op;
using ir::Ty;

// Endless recursion takes this many times longer until the stack is full, which is still less
// than a second. One call in a hundred rounds costs next to nothing.
constexpr int kRounds = 100;

// The operations where the order of the operands and of several steps makes no difference,
// and the operand that changes nothing.
std::optional<int64_t> neutral(const Instr& instr) {
  if (instr.ty != Ty::I64) return std::nullopt;
  switch (instr.op) {
    case Op::Add:
    case Op::Or:
    case Op::Xor: return 0;
    case Op::Mul: return 1;
    case Op::And: return -1;
    default: return std::nullopt;
  }
}

// A call at the end of a block, and what is done with its result before it is returned.
struct Site {
  Instr* call = nullptr;
  std::vector<Instr*> steps;  // the first one uses the call, each other one the one before
};

class Loop {
 public:
  explicit Loop(ir::Function& function) : function_(function) {}

  void run() {
    if (!hasOnlySafeWork()) return;
    findSites();
    if (sites_.empty()) return;
    makeHeader();
    for (const Site& site : sites_) jumpBack(site);
    finishReturns();
    function_.removeUnreachable();
  }

 private:
  bool isSelfCall(const Instr& instr) const {
    return instr.op == Op::Call && instr.imm == function_.index;
  }

  bool hasOnlySafeWork() {
    uses_.resize(function_.instrCount());
    for (const auto& block : function_.blocks) {
      for (const Instr* instr : block->instrs) {
        for (const Instr* arg : instr->args) ++uses_[arg->id];
        if (isSelfCall(*instr)) {
          ++calls_;
        } else if (instr->has(ir::kGuard | ir::kCall | ir::kAlloc)) {
          return false;
        }
      }
    }
    return calls_ > 0;
  }

  // The value that `block` returns, right there or in a block behind it that does nothing
  // else. Null if it does neither.
  static Instr* returnedBy(const Block& block) {
    const Instr* last = block.terminator();
    if (last->op == Op::Return) return last->args.empty() ? nullptr : last->args[0];
    if (last->op != Op::Jump) return nullptr;
    const Block& after = *block.succs[0];
    const Instr* phi = after.instrs[0];
    if (after.instrs.size() != 2 || phi->op != Op::Phi || after.instrs[1]->op != Op::Return) {
      return nullptr;
    }
    return phi->args[std::ranges::find(after.preds, &block) - after.preds.begin()];
  }

  void findSites() {
    for (const auto& block : function_.blocks) {
      if (std::optional<Site> site = siteIn(*block)) sites_.push_back(std::move(*site));
    }
    if (sites_.size() == calls_) return;
    // Half of the calls in `fib(n - 1) + fib(n - 2)` would stay. Adding up the other half and
    // counting the rounds costs as much as it saves, and on some processors more.
    std::erase_if(sites_, [](const Site& site) { return !site.steps.empty(); });
    operation_ = nullptr;
  }

  std::optional<Site> siteIn(Block& block) {
    Instr* returned = returnedBy(block);
    auto call = std::ranges::find_if(block.instrs.rbegin(), block.instrs.rend(),
                                     [&](const Instr* instr) { return isSelfCall(*instr); });
    if (!returned || call == block.instrs.rend()) return std::nullopt;
    Site site{*call, {}};
    Instr* result = *call;
    // What comes behind the call now happens before it, so it must not depend on anything
    // that the call does.
    for (auto i = call.base(); i != block.instrs.end() - 1; ++i) {
      if (!(*i)->has(ir::kPure)) return std::nullopt;
      if (std::ranges::find((*i)->args, result) == (*i)->args.end()) continue;
      bool isStep = neutral(**i) && (*i)->args[0] != (*i)->args[1] && uses_[result->id] == 1 &&
                    (!operation_ || operation_->op == (*i)->op);
      if (!isStep) return std::nullopt;
      site.steps.push_back(result = *i);
      if (site.steps[0]->op != result->op) return std::nullopt;
    }
    if (result != returned || uses_[result->id] != 1) return std::nullopt;
    if (!site.steps.empty()) operation_ = site.steps[0];
    return site;
  }

  // The parameters stay in the first block. Behind them the loop starts, with a phi for each.
  void makeHeader() {
    Block* entry = function_.entry();
    header_ = function_.addBlock();
    header_->succs = std::move(entry->succs);
    entry->succs.clear();
    for (Block* succ : header_->succs) std::ranges::replace(succ->preds, entry, header_);
    std::vector<Instr*> old = std::move(entry->instrs);
    entry->instrs.clear();
    Replacements replacements(function_);
    std::vector<Instr*> rest;
    for (Instr* instr : old) {
      if (instr->op != Op::Param) {
        rest.push_back(instr);
        continue;
      }
      Instr* param = function_.append(entry, Op::Param, instr->ty, {}, instr->imm, instr->loc);
      Instr* phi = function_.append(header_, Op::Phi, instr->ty, {param}, 0, instr->loc);
      parameters_.push_back({static_cast<size_t>(instr->imm), phi});
      replacements.replace(instr, phi);
    }
    auto variable = [&](int64_t start) {
      Instr* first = function_.append(entry, Op::Const, Ty::I64, {}, start);
      return function_.append(header_, Op::Phi, Ty::I64, {first});
    };
    left_ = variable(kRounds);
    if (operation_) total_ = variable(*neutral(*operation_));
    for (Instr* instr : rest) {
      instr->block = header_;
      header_->instrs.push_back(instr);
    }
    function_.append(entry, Op::Jump, Ty::Void);
    ir::connect(entry, header_);
    replacements.apply();
  }

  // Whoever returns a value adds the total to it.
  void finishReturns() {
    if (!total_) return;
    for (const auto& block : function_.blocks) {
      Instr* last = block->terminator();
      if (last->op != Op::Return) continue;
      block->instrs.pop_back();
      last->args[0] = function_.append(block.get(), operation_->op, Ty::I64,
                                       {total_, last->args[0]}, 0, last->loc);
      block->instrs.push_back(last);
    }
  }

  // Behind the block of the call there are two ways now: back to the start, and to a block
  // that does what the program says.
  void jumpBack(const Site& site) {
    Block* block = site.call->block;
    Block* again = function_.addBlock();
    Block* call = function_.addBlock();
    call->isRare = true;
    auto isMoved = [&](Instr* instr) {
      return instr == site.call || instr->has(ir::kTerminator) ||
             std::ranges::find(site.steps, instr) != site.steps.end();
    };
    for (Instr* instr : block->instrs) {
      if (!isMoved(instr)) continue;
      instr->block = call;
      call->instrs.push_back(instr);
    }
    std::erase_if(block->instrs, isMoved);
    call->succs = std::move(block->succs);
    block->succs.clear();
    for (Block* succ : call->succs) std::ranges::replace(succ->preds, block, call);

    Loc loc = site.call->loc;
    auto number = [&](Block* where, int64_t value) {
      return function_.append(where, Op::Const, Ty::I64, {}, value, loc);
    };
    Instr* isLeft =
        function_.append(block, Op::Lt, Ty::Bool, {number(block, 0), left_}, 0, loc);
    function_.append(block, Op::Branch, Ty::Void, {isLeft}, 0, loc);
    ir::connect(block, again);
    ir::connect(block, call);

    Instr* total = total_;
    const Instr* result = site.call;
    for (const Instr* step : site.steps) {
      Instr* other = step->args[step->args[0] == result];
      total = function_.append(again, step->op, Ty::I64, {total, other}, 0, step->loc);
      result = step;
    }
    left_->args.push_back(
        function_.append(again, Op::Add, Ty::I64, {left_, number(again, -1)}, 0, loc));
    if (total_) total_->args.push_back(total);
    for (auto [index, phi] : parameters_) phi->args.push_back(site.call->args[index]);
    function_.append(again, Op::Jump, Ty::Void, {}, 0, loc);
    ir::connect(again, header_);
  }

  ir::Function& function_;
  std::vector<int> uses_;  // by instruction
  size_t calls_ = 0;       // of the function itself
  std::vector<Site> sites_;
  const Instr* operation_ = nullptr;  // one of the steps, all of which do the same
  Block* header_ = nullptr;
  std::vector<std::pair<size_t, Instr*>> parameters_;  // the number and the phi
  Instr* left_ = nullptr;   // the phi for the rounds that are left until the next real call
  Instr* total_ = nullptr;  // the phi for everything that was added so far, if anything is
};

}  // namespace

void loopRecursion(ir::Function& function) {
  Loop(function).run();
}

}  // namespace loonie::opt
