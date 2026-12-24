#include "opt/equality.h"

#include <algorithm>
#include <string>
#include <utility>
#include <vector>

#include "runtime/abi.h"

namespace loonie::opt {
namespace {

using ir::Block;
using ir::Instr;
using ir::Op;
using ir::Ty;
using runtime::Fn;

constexpr size_t kMostBytes = 4;  // more would take longer than a call

// `string == literal`, with the literal on either side.
struct Comparison {
  Instr* string = nullptr;
  Instr* literal = nullptr;
};

Comparison findComparison(const Instr& instr) {
  if (instr.op != Op::Runtime || static_cast<Fn>(instr.imm) != Fn::StringEqual) return {};
  auto [a, b] = std::pair(instr.args[0], instr.args[1]);
  if (a->op == Op::String) std::swap(a, b);
  if (a->op == Op::String || b->op != Op::String) return {};
  return {a, b};
}

// Writes the tests for one comparison. All of them lead to the block `after_` with the result.
class Writer {
 public:
  Writer(ir::Function& function, Block* block, size_t at)
      : function_(function), result_(block->instrs[at]), here_(block),
        after_(splitAt(function, block, at)) {}

  // Returns the block with what follows the comparison.
  Block* run(const Comparison& comparison) {
    const std::string& text = function_.module->strings[comparison.literal->imm];
    Instr* string = comparison.string;
    Instr* unequal = number(0);
    Instr* length = emit(Op::StringLen, Ty::I64, {string});
    goOnIfEqual(length, number(std::ssize(text)), unequal);
    Instr* last = nullptr;
    if (text.size() > kMostBytes) {
      last = emit(Op::Runtime, Ty::I64, {string, comparison.literal},
                  static_cast<int64_t>(Fn::StringEqual));
    } else {
      Instr* data = text.empty() ? nullptr : emit(Op::StringData, Ty::I64, {string});
      for (size_t i = 0; i < text.size(); ++i) {
        Instr* byte = emit(Op::StringByte, Ty::I64, {string, data, number(i)});
        goOnIfEqual(byte, number(static_cast<unsigned char>(text[i])), unequal);
      }
      last = number(1);
    }
    emit(Op::Jump, Ty::Void, {});
    connect(here_, after_);
    results_.push_back(last);
    // The old call becomes the phi of all results, so whoever used it does not notice.
    result_->op = Op::Phi;
    result_->args = std::move(results_);
    result_->imm = 0;
    result_->block = after_;
    after_->instrs.insert(after_->instrs.begin(), result_);
    return after_;
  }

 private:
  Instr* emit(Op op, Ty ty, std::vector<Instr*> args, int64_t imm = 0) {
    Instr* instr = function_.append(here_, op, ty, std::move(args), imm, result_->loc);
    instr->inlinedAt = result_->inlinedAt;
    return instr;
  }
  Instr* number(int64_t value) { return emit(Op::Const, Ty::I64, {}, value); }

  // Otherwise the comparison is over.
  void goOnIfEqual(Instr* a, Instr* b, Instr* otherwise) {
    emit(Op::Branch, Ty::Void, {emit(Op::Eq, Ty::Bool, {a, b})});
    Block* next = function_.addBlock();
    connect(here_, next);
    connect(here_, after_);
    results_.push_back(otherwise);
    here_ = next;
  }

  ir::Function& function_;
  Instr* result_;
  Block* here_;  // where the next instruction goes
  Block* after_;
  std::vector<Instr*> results_;  // by predecessor of `after_`
};

// Rewrites the first comparison of a block. Returns the block with all that follows it, or null.
Block* rewriteFirst(ir::Function& function, Block* block) {
  for (size_t i = 0; i < block->instrs.size(); ++i) {
    Comparison comparison = findComparison(*block->instrs[i]);
    if (comparison.string) return Writer(function, block, i).run(comparison);
  }
  return nullptr;
}

}  // namespace

void compareInPlace(ir::Function& function) {
  // Not the new blocks: a call that is left in one of them stays.
  size_t count = function.blocks.size();
  for (size_t b = 0; b < count; ++b) {
    Block* block = function.blocks[b].get();
    while (block && !block->isRare) block = rewriteFirst(function, block);
  }
  function.removeUnreachable();
}

}  // namespace loonie::opt
