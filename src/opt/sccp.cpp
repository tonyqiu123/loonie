#include "opt/sccp.h"

#include <set>

#include "opt/evaluate.h"
#include "opt/rewrite.h"

namespace loonie::opt {
namespace {

using ir::Block;
using ir::Instr;
using ir::Op;

// What is known about a value. It only ever moves down this list, so the search ends.
struct Fact {
  enum State { Unseen, Constant, Varies } state = Unseen;
  int64_t bits = 0;
  bool operator==(const Fact&) const = default;
};

class Propagation {
 public:
  explicit Propagation(ir::Function& function)
      : function_(function), facts_(function.instrCount()), users_(function.instrCount()) {
    for (const auto& block : function.blocks) {
      for (Instr* instr : block->instrs) {
        for (const Instr* arg : instr->args) users_[arg->id].push_back(instr);
      }
    }
  }

  void run() {
    enter(nullptr, function_.entry());
    while (!edges_.empty() || !changed_.empty()) {
      if (!changed_.empty()) {
        Instr* instr = changed_.back();
        changed_.pop_back();
        if (entered_.contains(instr->block)) visit(instr);
        continue;
      }
      auto [from, to] = edges_.back();
      edges_.pop_back();
      bool isNew = entered_.insert(to).second;
      for (Instr* instr : to->instrs) {
        if (isNew || instr->op == Op::Phi) visit(instr);
      }
    }
    rewrite();
  }

 private:
  void enter(const Block* from, Block* to) {
    if (taken_.insert({from, to}).second) edges_.push_back({from, to});
  }

  void visit(Instr* instr) {
    if (instr->op == Op::Jump) return enter(instr->block, instr->block->succs[0]);
    if (instr->op == Op::Branch) {
      Fact condition = facts_[instr->args[0]->id];
      const auto& succs = instr->block->succs;
      if (condition.state == Fact::Unseen) return;
      if (condition.state == Fact::Varies || condition.bits) enter(instr->block, succs[0]);
      if (condition.state == Fact::Varies || !condition.bits) enter(instr->block, succs[1]);
      return;
    }
    Fact fact = instr->op == Op::Phi ? meet(instr) : compute(instr);
    if (fact == facts_[instr->id]) return;
    facts_[instr->id] = fact;
    for (Instr* user : users_[instr->id]) changed_.push_back(user);
  }

  Fact meet(const Instr* phi) const {
    Fact out;
    for (size_t i = 0; i < phi->args.size(); ++i) {
      if (!taken_.contains({phi->block->preds[i], phi->block})) continue;
      Fact in = facts_[phi->args[i]->id];
      if (in.state == Fact::Unseen) continue;
      if (in.state == Fact::Varies || (out.state == Fact::Constant && out.bits != in.bits)) {
        return {Fact::Varies};
      }
      out = in;
    }
    return out;
  }

  Fact compute(const Instr* instr) const {
    if (instr->isConst()) return {Fact::Constant, instr->imm};
    if (!instr->has(ir::kPure | ir::kGuard) || instr->args.empty()) return {Fact::Varies};
    std::vector<int64_t> operands;
    for (const Instr* arg : instr->args) {
      Fact fact = facts_[arg->id];
      if (fact.state == Fact::Unseen) return {};
      if (fact.state == Fact::Varies) return {Fact::Varies};
      operands.push_back(fact.bits);
    }
    auto result = evaluate(*instr, operands);
    return result ? Fact{Fact::Constant, *result} : Fact{Fact::Varies};
  }

  void rewrite() {
    Replacements replacements(function_);
    for (auto& block : function_.blocks) {
      if (!entered_.contains(block.get())) continue;
      std::vector<Instr*> old = std::move(block->instrs);
      std::vector<Instr*> constants;
      block->instrs.clear();
      for (Instr* instr : old) {
        Fact fact = instr->id < static_cast<int>(facts_.size()) ? facts_[instr->id] : Fact{};
        if (fact.state != Fact::Constant || instr->isConst()) {
          // Constants for phis have to wait until all phis are in place.
          if (instr->op != Op::Phi) flush(*block, constants);
          block->instrs.push_back(instr);
          continue;
        }
        Instr* constant = function_.create(Op::Const, instr->ty, {}, fact.bits, instr->loc);
        constants.push_back(constant);
        replacements.replace(instr, constant);
      }
    }
    // A branch on a constant is now easy to see for simplifyCfg, which also drops
    // the blocks that were never entered.
    replacements.apply();
  }

  static void flush(Block& block, std::vector<Instr*>& constants) {
    for (Instr* constant : constants) {
      constant->block = &block;
      block.instrs.push_back(constant);
    }
    constants.clear();
  }

  ir::Function& function_;
  std::vector<Fact> facts_;                  // by Instr::id
  std::vector<std::vector<Instr*>> users_;   // by Instr::id
  std::set<std::pair<const Block*, const Block*>> taken_;
  std::vector<std::pair<const Block*, Block*>> edges_;  // taken, but not followed yet
  std::set<const Block*> entered_;
  std::vector<Instr*> changed_;
};

}  // namespace

void propagateConstants(ir::Function& function) { Propagation(function).run(); }

}  // namespace loonie::opt
