#include "opt/threading.h"

#include <algorithm>
#include <optional>
#include <unordered_map>
#include <unordered_set>

#include "opt/evaluate.h"
#include "opt/mem2reg.h"
#include "opt/simplify.h"

namespace loonie::opt {
namespace {

using ir::Block;
using ir::Instr;
using ir::Op;
using ir::Ty;

class Threader {
 public:
  explicit Threader(ir::Function& function) : function_(function) {}

  // Returns whether it has changed anything.
  bool run() {
    function_.removeUnreachable();  // also puts the blocks in reverse postorder
    users_.assign(function_.instrCount(), {});
    int position = 0;
    for (const auto& block : function_.blocks) {
      position_[block.get()] = position++;
      for (Instr* instr : block->instrs) {
        for (const Instr* arg : instr->args) users_[arg->id].push_back(instr);
      }
    }
    for (const auto& block : function_.blocks) {
      if (!touched_.contains(block.get()) && isOnlyDecision(block.get())) skip(block.get());
    }
    if (touched_.empty()) return false;
    function_.removeUnreachable();
    promoteLocals(function_);
    return true;
  }

 private:
  // Nothing in the block may be needed behind it but its phis and constants.
  bool isOnlyDecision(const Block* block) const {
    if (block == function_.entry() || block->terminator()->op != Op::Branch) return false;
    // A way around the start of a loop would be a second entry into it.
    for (const Block* pred : block->preds) {
      if (position_.at(pred) >= position_.at(block)) return false;
    }
    return std::ranges::all_of(block->instrs, [&](const Instr* instr) {
      if (instr->op == Op::Phi || instr->isConst() || instr == block->terminator()) return true;
      return instr->has(ir::kPure) && std::ranges::all_of(users_[instr->id], [&](Instr* user) {
               return user->block == block && user->op != Op::Phi;
             });
    });
  }

  // Which way the block goes if control comes from one predecessor.
  static std::optional<bool> outcomeFrom(const Block* block, size_t pred) {
    std::unordered_map<const Instr*, const Instr*> merged;  // by phi, what comes from there
    std::unordered_map<const Instr*, int64_t> known;
    auto find = [&](const Instr* instr) -> std::optional<int64_t> {
      if (instr->isConst()) return instr->imm;
      auto found = known.find(instr);
      return found == known.end() ? std::nullopt : std::optional(found->second);
    };
    for (const Instr* instr : block->instrs) {
      if (instr->op == Op::Phi) {
        const Instr* value = merged[instr] = instr->args[pred];
        if (value->isConst()) known[instr] = value->imm;
      } else if (instr->has(ir::kPure)) {
        std::vector<int64_t> operands;
        for (const Instr* arg : instr->args) {
          if (auto value = find(arg)) operands.push_back(*value);
        }
        std::optional<int64_t> result;
        if (operands.size() == instr->args.size()) {
          result = evaluate(*instr, operands);
        } else if (instr->op == Op::Eq && operands.size() == 1 && operands[0] == 0) {
          // An object is not null, whichever one it is.
          for (const Instr* arg : instr->args) {
            if (merged.contains(arg)) arg = merged[arg];
            if (arg->ty == Ty::Ref && isNeverNull(arg)) result = 0;
          }
        }
        if (result) known[instr] = *result;
      }
    }
    auto condition = find(block->terminator()->args[0]);
    if (!condition) return std::nullopt;
    return *condition != 0;
  }

  void skip(Block* block) {
    struct Shortcut { Block *pred, *target; };
    std::vector<Shortcut> shortcuts;
    for (size_t i = 0; i < block->preds.size(); ++i) {
      Block* pred = block->preds[i];
      auto outcome = outcomeFrom(block, i);
      if (!outcome) continue;
      Block* target = block->succs[*outcome ? 0 : 1];
      // With two edges between the same blocks, a phi could not tell them apart.
      if (std::ranges::count(block->preds, pred) != 1) continue;
      if (std::ranges::count(target->preds, pred) != 0) continue;
      shortcuts.push_back({pred, target});
    }
    if (shortcuts.empty() || !touch(block)) return;

    std::vector<Instr*> phis;
    for (Instr* instr : block->instrs) {
      if (instr->op == Op::Phi) phis.push_back(instr);
    }
    // The block does not dominate its targets any more. Constants move up, and phis
    // become variables again, so that mem2reg can place them anew.
    Block* entry = function_.entry();
    std::erase_if(block->instrs, [&](Instr* instr) {
      if (!instr->isConst()) return false;
      instr->block = entry;
      entry->instrs.insert(entry->instrs.end() - 1, instr);
      return true;
    });
    std::vector<int64_t> locals;
    for (Instr* phi : phis) {
      locals.push_back(static_cast<int64_t>(function_.locals.size()));
      function_.locals.push_back({"", phi->ty});
      for (size_t i = 0; i < block->preds.size(); ++i) {
        insertAtEnd(block->preds[i],
                    function_.create(Op::LocalSet, Ty::Void, {phi->args[i]}, locals.back()));
      }
    }
    for (auto [pred, target] : shortcuts) {
      auto from = std::ranges::find(block->preds, pred) - block->preds.begin();
      auto edge = std::ranges::find(target->preds, block) - target->preds.begin();
      // redirect() drops the operands of this predecessor from the phis of `block`, so
      // look them up before.
      std::unordered_map<const Instr*, Instr*> values;
      for (Instr* phi : target->instrs) {
        if (phi->op != Op::Phi) break;
        Instr* value = phi->args[edge];
        bool isOwn = value->op == Op::Phi && value->block == block;
        values[phi] = isOwn ? value->args[from] : value;
      }
      redirect(pred, block, target, [&](const Instr* phi) { return values.at(phi); });
    }
    for (size_t i = 0; i < phis.size(); ++i) readVariable(phis[i], locals[i]);
    std::erase_if(block->instrs, [](const Instr* instr) { return instr->op == Op::Phi; });
  }

  // Whatever used the phi reads the variable now.
  void readVariable(Instr* phi, int64_t local) {
    for (Instr* user : users_[phi->id]) {
      for (size_t i = 0; i < user->args.size(); ++i) {
        if (user->args[i] != phi) continue;
        Instr* get = function_.create(Op::LocalGet, phi->ty, {}, local, phi->loc);
        if (user->op == Op::Phi) {
          insertAtEnd(user->block->preds[i], get);
        } else {
          get->block = user->block;
          auto& instrs = user->block->instrs;
          instrs.insert(std::ranges::find(instrs, user), get);
        }
        user->args[i] = get;
      }
    }
  }

  static void insertAtEnd(Block* block, Instr* instr) {
    instr->block = block;
    block->instrs.insert(block->instrs.end() - 1, instr);
  }

  // What is known about users is out of date around a block that has changed. So each part
  // of the graph changes once per round. Returns false if this one has already.
  bool touch(Block* block) {
    std::vector<const Block*> around = {block};
    around.insert(around.end(), block->preds.begin(), block->preds.end());
    around.insert(around.end(), block->succs.begin(), block->succs.end());
    for (const Instr* instr : block->instrs) {
      if (instr->op != Op::Phi) continue;
      for (const Instr* user : users_[instr->id]) {
        around.push_back(user->block);
        if (user->op != Op::Phi) continue;
        around.insert(around.end(), user->block->preds.begin(), user->block->preds.end());
      }
    }
    if (std::ranges::any_of(around, [&](const Block* b) { return touched_.contains(b); })) {
      return false;
    }
    touched_.insert(around.begin(), around.end());
    return true;
  }

  ir::Function& function_;
  std::vector<std::vector<Instr*>> users_;  // by Instr::id
  std::unordered_map<const Block*, int> position_;
  std::unordered_set<const Block*> touched_;
};

}  // namespace

void threadJumps(ir::Function& function) {
  // This ends, because every round sends edges further ahead, or to the start of a loop,
  // which is never skipped.
  while (Threader(function).run()) {
  }
}

}  // namespace loonie::opt
