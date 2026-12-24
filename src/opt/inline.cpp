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

using BlockMap = std::unordered_map<const Block*, Block*>;
using ValueMap = std::unordered_map<const Instr*, Instr*>;

// Copies all blocks of `from` into `to`. Instructions that `values` already has a
// replacement for are left out, and `values` gets the others.
BlockMap copyBlocks(const Function& from, Function& to, ValueMap& values) {
  BlockMap blocks;
  std::vector<std::pair<const Instr*, Instr*>> copies;
  for (const auto& block : from.blocks) blocks[block.get()] = to.addBlock();
  for (const auto& block : from.blocks) {
    for (const Instr* instr : block->instrs) {
      if (values.contains(instr)) continue;
      Instr* copy =
          to.append(blocks[block.get()], instr->op, instr->ty, {}, instr->imm, instr->loc);
      copy->type = instr->type;
      copy->inlinedAt = instr->inlinedAt;
      values[instr] = copy;
      copies.push_back({instr, copy});
    }
  }
  for (auto [instr, copy] : copies) {
    for (const Instr* arg : instr->args) copy->args.push_back(values.at(arg));
  }
  for (const auto& block : from.blocks) {
    for (Block* pred : block->preds) blocks[block.get()]->preds.push_back(blocks[pred]);
    for (Block* succ : block->succs) blocks[block.get()]->succs.push_back(blocks[succ]);
  }
  return blocks;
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
    findUnused();
  }

 private:
  enum State { New, Active, Done };

  void process(Function& function) {
    if (state_[function.index] != New) return;
    state_[function.index] = Active;
    for (const auto& block : function.blocks) {
      for (const Instr* instr : block->instrs) {
        // A closure too: whoever calls it may find out later which function it holds.
        bool isClosure = instr->op == Op::StaticClosure || instr->op == Op::NewClosure;
        int callee = isClosure ? static_cast<int>(instr->imm) : calleeOf(*instr);
        if (callee >= 0) process(*module_.functions[callee]);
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
    unrollRecursion(function);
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

  // Puts one copy of a small recursive function into itself, so that every second call
  // disappears.
  void unrollRecursion(Function& function) {
    if (sizeOf(function) > kSmall) return;
    std::vector<Instr*> calls;
    for (const auto& block : function.blocks) {
      for (Instr* instr : block->instrs) {
        if (calleeOf(*instr) == function.index && instr->inlinedAt < 0) calls.push_back(instr);
      }
    }
    if (calls.empty()) return;
    // The copies are taken from the function as it is now.
    Function original;
    ValueMap values;
    copyBlocks(function, original, values);
    original.index = function.index;
    original.inlineSites = function.inlineSites;
    for (Instr* call : calls) {
      auto at = std::ranges::find(call->block->instrs, call) - call->block->instrs.begin();
      expand(function, call->block, at, original);
    }
  }

  // Functions whose calls have all been inlined need no code of their own.
  void findUnused() {
    for (auto& function : module_.functions) function->isUsed = false;
    std::vector<Function*> work = {module_.functions[module_.entry].get()};
    work[0]->isUsed = true;
    while (!work.empty()) {
      Function* function = work.back();
      work.pop_back();
      for (const auto& block : function->blocks) {
        for (const Instr* instr : block->instrs) {
          bool isUse = instr->op == Op::Call || instr->op == Op::StaticClosure ||
                       instr->op == Op::NewClosure;
          if (!isUse || module_.functions[instr->imm]->isUsed) continue;
          module_.functions[instr->imm]->isUsed = true;
          work.push_back(module_.functions[instr->imm].get());
        }
      }
    }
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

    ValueMap values;
    for (const auto& original : callee.blocks) {
      for (const Instr* instr : original->instrs) {
        if (instr->op == Op::Param) values[instr] = args[instr->imm];
        if (instr->op == Op::Closure) values[instr] = closure;
      }
    }
    BlockMap blocks = copyBlocks(callee, function, values);
    std::vector<Instr*> results;
    for (const auto& original : callee.blocks) {
      Block* copy = blocks[original.get()];
      for (Instr* instr : copy->instrs) {
        instr->inlinedAt = instr->inlinedAt < 0 ? site : firstNested + instr->inlinedAt;
      }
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
