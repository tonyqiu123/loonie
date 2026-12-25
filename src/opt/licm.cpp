#include "opt/licm.h"

#include <algorithm>

#include "ir/dominators.h"
#include "ir/loops.h"
#include "opt/cfg.h"
#include "opt/memory.h"
#include "opt/nulls.h"

namespace loonie::opt {
namespace {

using ir::Block;
using ir::Instr;
using ir::Loop;
using ir::Loops;
using ir::Op;

// Whether running it is harmless even if the program would not have got there. Checks
// can have been removed because of a branch, so the operands must prove it.
bool canRunEarly(const Instr& instr, const Block* preheader, const Nulls& nulls) {
  // Comparing null is fine, but everything else reads the object.
  if (instr.op != Op::Eq && instr.op != Op::Select &&
      std::ranges::any_of(instr.args, [&](const Instr* arg) {
        return nulls.canBeNull(arg, preheader);
      })) {
    return false;
  }
  switch (instr.op) {
    case Op::Div:
    case Op::Mod: {
      const Instr& divisor = *instr.args[1];
      return divisor.isConst() ? divisor.imm != 0 : divisor.op == Op::CheckNonZero;
    }
    // Before its let statement a global contains null, and whatever reads through that
    // would be moved next. Its check has to come first.
    case Op::GlobalGet: return instr.ty != ir::Ty::Ref;
    // Harmless itself, but reading the string would be next.
    case Op::ByteString: {
      const Instr& byte = *instr.args[0];
      return byte.isConst() ? 0 <= byte.imm && byte.imm <= 255 : byte.op == Op::CheckChar;
    }
    // Only the match in front of them tells that the enum is this variant.
    case Op::EnumGet:
    case Op::Payload: return false;
    case Op::StringByte:
    case Op::ItemGet: return instr.args[2]->op == Op::CheckIndex;
    default: return instr.has(ir::kPure | ir::kRead);
  }
}

class Hoister {
 public:
  explicit Hoister(ir::Function& function)
      : dominators_(function),
        loops_(function, dominators_),
        kinds_(function),
        nulls_(function, dominators_) {}

  void run() {
    // Inner loops first. What leaves an inner loop can then leave the outer one too.
    for (const auto& loop : loops_.all()) hoistFrom(*loop);
  }

 private:
  void hoistFrom(const Loop& loop) {
    Block* preheader = nullptr;
    for (Block* pred : loop.header->preds) {
      if (!loops_.contains(&loop, pred)) preheader = pred;
    }
    written_.assign(kinds_.count(), false);
    for (const Block* block : loop.blocks) {
      for (const Instr* instr : block->instrs) {
        for (int kind = 0; kind < kinds_.count(); ++kind) {
          if (kinds_.mayWrite(*instr, kind)) written_[kind] = true;
        }
      }
    }
    // Moving one instruction can make others invariant.
    bool changed = true;
    while (changed) {
      changed = false;
      for (Block* block : loop.blocks) changed |= hoistFrom(loop, block, preheader);
    }
  }

  bool hoistFrom(const Loop& loop, Block* block, Block* preheader) {
    // The start of the header runs in every round, and in the first round nothing
    // else has happened yet.
    bool runsFirst = block == loop.header;
    size_t before = block->instrs.size();
    std::erase_if(block->instrs, [&](Instr* instr) {
      if (instr->op == Op::Phi) return false;
      if (!isInvariant(loop, *instr) || !(canRunEarly(*instr, preheader, nulls_) || runsFirst)) {
        if (instr->has(ir::kGuard | ir::kWrite | ir::kCall | ir::kAlloc)) runsFirst = false;
        return false;
      }
      instr->block = preheader;
      preheader->instrs.insert(preheader->instrs.end() - 1, instr);
      return true;
    });
    return block->instrs.size() != before;
  }

  bool isInvariant(const Loop& loop, const Instr& instr) const {
    if (!instr.has(ir::kPure | ir::kRead | ir::kGuard)) return false;
    if (instr.has(ir::kRead) && written_[kinds_.of(instr)]) return false;
    return std::ranges::none_of(instr.args, [&](const Instr* arg) {
      return loops_.contains(&loop, arg->block);
    });
  }

  ir::Dominators dominators_;
  Loops loops_;
  MemoryKinds kinds_;
  Nulls nulls_;
  std::vector<bool> written_;  // by kind, in the current loop
};

}  // namespace

void hoistInvariants(ir::Function& function) {
  addPreheaders(function);
  Hoister(function).run();
}

}  // namespace loonie::opt
