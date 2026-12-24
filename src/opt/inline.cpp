#include "opt/inline.h"

#include <algorithm>
#include <unordered_map>

#include "opt/rewrite.h"

namespace loonie::opt {
namespace {

using ir::Block;
using ir::Function;
using ir::Instr;
using ir::Op;

// Sizes are counted in instructions that end up in the machine code.
constexpr int kSmall = 40;          // always worth it: about the cost of the call
constexpr int kOnlyUse = 400;       // for a function with a single call
constexpr int kLargestCaller = 4000;

int sizeOf(const Function& function) {
  int size = 0;
  for (const auto& block : function.blocks) {
    for (const Instr* instr : block->instrs) {
      size += !instr->isConst() && instr->op != Op::Param && instr->op != Op::Phi;
    }
  }
  return size;
}

// The function that a call runs, if that is known, or -1.
int calleeOf(const Instr& call) {
  if (call.op == Op::Call) return static_cast<int>(call.imm);
  if (call.op != Op::CallClosure) return -1;
  const Instr* closure = call.args[0];
  bool known = closure->op == Op::StaticClosure || closure->op == Op::NewClosure;
  return known ? static_cast<int>(closure->imm) : -1;
}

class Inliner {
 public:
  explicit Inliner(ir::Module& module)
      : module_(module), state_(module.functions.size()), uses_(module.functions.size()) {}

  void run() {
    for (const auto& function : module_.functions) {
      for (const auto& block : function->blocks) {
        for (const Instr* instr : block->instrs) {
          bool isUse = instr->op == Op::Call || instr->op == Op::StaticClosure ||
                       instr->op == Op::NewClosure;
          if (isUse) ++uses_[instr->imm];
        }
      }
    }
    // The functions that are called come before their callers, so that whole chains of
    // small functions disappear.
    for (auto& function : module_.functions) process(*function);
  }

 private:
  enum State { New, Active, Done };

  void process(Function& function) {
    if (state_[function.index] != New) return;
    state_[function.index] = Active;
    for (const auto& block : function.blocks) {
      for (const Instr* instr : block->instrs) {
        if (int callee = calleeOf(*instr); callee >= 0) process(*module_.functions[callee]);
      }
    }
    int size = sizeOf(function);
    // Blocks that get added are looked at too: they can contain more calls whose
    // callee is known only now.
    for (size_t b = 0; b < function.blocks.size(); ++b) {
      Block* block = function.blocks[b].get();
      for (size_t i = 0; i < block->instrs.size(); ++i) {
        Instr* call = block->instrs[i];
        int callee = calleeOf(*call);
        if (callee < 0 || !isWorthIt(function, *call, callee, size)) continue;
        size += sizeOf(*module_.functions[callee]);
        expand(function, block, i, *module_.functions[callee]);
        break;  // the rest of this block is in a new one
      }
    }
    function.removeUnreachable();
    state_[function.index] = Done;
  }

  bool isWorthIt(const Function& caller, const Instr& call, int callee, int callerSize) const {
    // Recursion, directly or through functions that are inlined here already.
    if (state_[callee] != Done) return false;
    for (int at = call.inlinedAt; at >= 0; at = caller.inlineSites[at].parent) {
      if (caller.inlineSites[at].callee == callee) return false;
    }
    int size = sizeOf(*module_.functions[callee]);
    if (callerSize + size > kLargestCaller) return false;
    return size <= (uses_[callee] == 1 ? kOnlyUse : kSmall);
  }

  // Replaces instruction number `at` of `block`, a call, by a copy of `callee`.
  void expand(Function& function, Block* block, size_t at, const Function& callee) {
    Instr* call = block->instrs[at];
    std::vector<Instr*> args = call->args;
    Instr* closure = nullptr;
    if (call->op == Op::CallClosure) {
      closure = args[0];
      args.erase(args.begin());
    }

    // What follows the call moves to a block of its own.
    Block* after = function.addBlock();
    after->instrs.assign(block->instrs.begin() + at + 1, block->instrs.end());
    block->instrs.resize(at);
    for (Instr* instr : after->instrs) instr->block = after;
    after->succs = std::move(block->succs);
    block->succs.clear();
    for (Block* succ : after->succs) std::ranges::replace(succ->preds, block, after);

    int site = static_cast<int>(function.inlineSites.size());
    function.inlineSites.push_back({callee.index, call->loc, call->inlinedAt});
    int firstNested = site + 1;
    for (ir::InlineSite nested : callee.inlineSites) {
      nested.parent = nested.parent < 0 ? site : firstNested + nested.parent;
      function.inlineSites.push_back(nested);
    }

    std::unordered_map<const Block*, Block*> blocks;
    std::unordered_map<const Instr*, Instr*> values;
    for (const auto& original : callee.blocks) blocks[original.get()] = function.addBlock();
    for (const auto& original : callee.blocks) {
      for (const Instr* instr : original->instrs) {
        if (instr->op == Op::Param) {
          values[instr] = args[instr->imm];
        } else if (instr->op == Op::Closure) {
          values[instr] = closure;
        } else {
          Instr* copy = function.append(blocks[original.get()], instr->op, instr->ty, {},
                                        instr->imm, instr->loc);
          copy->type = instr->type;
          copy->inlinedAt = instr->inlinedAt < 0 ? site : firstNested + instr->inlinedAt;
          values[instr] = copy;
        }
      }
    }
    std::vector<Instr*> results;
    for (const auto& original : callee.blocks) {
      Block* copy = blocks[original.get()];
      for (const Instr* instr : original->instrs) {
        if (instr->op == Op::Param || instr->op == Op::Closure) continue;
        for (const Instr* arg : instr->args) values[instr]->args.push_back(values.at(arg));
      }
      for (Block* pred : original->preds) copy->preds.push_back(blocks[pred]);
      for (Block* succ : original->succs) copy->succs.push_back(blocks[succ]);
      Instr* last = copy->terminator();
      if (last->op != Op::Return) continue;
      if (!last->args.empty()) results.push_back(last->args[0]);
      last->op = Op::Jump;
      last->args.clear();
      connect(copy, after);
    }
    function.append(block, Op::Jump, ir::Ty::Void);
    connect(block, blocks[callee.entry()]);

    if (results.empty()) return;  // no result, or it never returns and `after` is dead
    Instr* result = results[0];
    if (results.size() > 1) {
      result = function.create(Op::Phi, call->ty, results);
      result->block = after;
      after->instrs.insert(after->instrs.begin(), result);
    }
    Replacements replacements(function);
    replacements.replace(call, result);
    replacements.apply();
  }

  ir::Module& module_;
  std::vector<State> state_;  // by function
  std::vector<int> uses_;     // by function
};

}  // namespace

void inlineCalls(ir::Module& module) { Inliner(module).run(); }

}  // namespace loonie::opt
