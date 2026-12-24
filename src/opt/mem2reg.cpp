#include "opt/mem2reg.h"

#include <unordered_map>

#include "ir/dominators.h"
#include "opt/rewrite.h"

namespace loonie::opt {
namespace {

using ir::Block;
using ir::Instr;
using ir::Op;

// The algorithm of Cytron et al.: put phis on the dominance frontiers of the
// assignments, then walk the dominator tree and give every read its value. A phi is
// placed only where the variable is still going to be read ("pruned" SSA).
class Promoter {
 public:
  Promoter(ir::Function& function, bool keepVariables)
      : function_(function),
        keepVariables_(keepVariables),
        dominators_(function),
        replacements_(function) {}

  void run() {
    if (function_.locals.empty()) return;
    findLiveVariables();
    placePhis();
    rename();
    replacements_.apply();
    for (auto& block : function_.blocks) {
      std::erase_if(block->instrs, [&](Instr* instr) {
        return instr->op == Op::LocalSet &&
               !(keepVariables_ && function_.locals[instr->imm].type);
      });
    }
    if (!keepVariables_) function_.locals.clear();
  }

 private:
  struct Facts {
    std::vector<bool> readFirst;  // read before any assignment in the block
    std::vector<bool> assigned;
    std::vector<bool> liveIn;
  };

  void findLiveVariables() {
    size_t count = function_.locals.size();
    for (auto& block : function_.blocks) {
      Facts& facts = facts_[block.get()];
      facts.readFirst.resize(count);
      facts.assigned.resize(count);
      for (Instr* instr : block->instrs) {
        if (instr->op == Op::LocalGet && !facts.assigned[instr->imm]) {
          facts.readFirst[instr->imm] = true;
        }
        if (instr->op == Op::LocalSet) facts.assigned[instr->imm] = true;
      }
      facts.liveIn = facts.readFirst;
    }
    bool changed = true;
    while (changed) {
      changed = false;
      for (auto block = function_.blocks.rbegin(); block != function_.blocks.rend(); ++block) {
        Facts& facts = facts_[block->get()];
        for (Block* succ : (*block)->succs) {
          const Facts& next = facts_[succ];
          for (size_t i = 0; i < count; ++i) {
            if (next.liveIn[i] && !facts.assigned[i] && !facts.liveIn[i]) {
              facts.liveIn[i] = changed = true;
            }
          }
        }
      }
    }
  }

  void placePhis() {
    for (size_t i = 0; i < function_.locals.size(); ++i) {
      std::vector<Block*> work;
      for (auto& block : function_.blocks) {
        if (facts_[block.get()].assigned[i]) work.push_back(block.get());
      }
      while (!work.empty()) {
        Block* block = work.back();
        work.pop_back();
        for (Block* join : dominators_.frontier(block)) {
          if (!facts_[join].liveIn[i]) continue;
          auto& phi = phis_[join][static_cast<int>(i)];
          if (phi) continue;
          phi = function_.create(Op::Phi, function_.locals[i].ty,
                                 std::vector<Instr*>(join->preds.size()));
          phi->block = join;
          work.push_back(join);  // a phi is an assignment too
        }
      }
    }
    for (auto& [block, phis] : phis_) {
      // In the order of the variables, to keep dumps stable.
      std::vector<Instr*> list;
      for (size_t i = 0; i < function_.locals.size(); ++i) {
        if (auto phi = phis.find(static_cast<int>(i)); phi != phis.end()) {
          list.push_back(phi->second);
        }
      }
      block->instrs.insert(block->instrs.begin(), list.begin(), list.end());
    }
  }

  void rename() {
    struct Visit {
      Block* block;
      std::vector<Instr*> values;  // of every variable, on entry
    };
    std::vector<Visit> stack;
    stack.push_back({function_.entry(), std::vector<Instr*>(function_.locals.size())});
    while (!stack.empty()) {
      auto [block, values] = std::move(stack.back());
      stack.pop_back();
      for (auto& [variable, phi] : phis_[block]) values[variable] = phi;
      for (Instr* instr : block->instrs) {
        if (instr->op == Op::LocalGet) replacements_.replace(instr, values[instr->imm]);
        if (instr->op == Op::LocalSet) values[instr->imm] = instr->args[0];
      }
      for (Block* succ : block->succs) {
        for (auto& [variable, phi] : phis_[succ]) {
          for (size_t i = 0; i < succ->preds.size(); ++i) {
            if (succ->preds[i] == block) phi->args[i] = values[variable];
          }
        }
      }
      for (Block* child : dominators_.children(block)) stack.push_back({child, values});
    }
  }

  ir::Function& function_;
  bool keepVariables_;
  ir::Dominators dominators_;
  Replacements replacements_;
  std::unordered_map<Block*, Facts> facts_;
  std::unordered_map<Block*, std::unordered_map<int, Instr*>> phis_;
};

}  // namespace

void promoteLocals(ir::Function& function) { Promoter(function, false).run(); }
void promoteAndKeepLocals(ir::Function& function) { Promoter(function, true).run(); }

}  // namespace loonie::opt
