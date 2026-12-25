#include "opt/licm.h"

#include <algorithm>

#include "ir/dominators.h"
#include "ir/loops.h"
#include "opt/memory.h"

namespace loonie::opt {
namespace {

using ir::Block;
using ir::Instr;
using ir::Loop;
using ir::Loops;
using ir::Op;

// Gives every loop a block in front of it that goes nowhere else.
void addPreheaders(ir::Function& function) {
  ir::Dominators dominators(function);
  Loops loops(function, dominators);
  for (const auto& loop : loops.all()) {
    Block* header = loop->header;
    std::vector<Block*> outside;
    for (Block* pred : header->preds) {
      if (!loops.contains(loop.get(), pred)) outside.push_back(pred);
    }
    if (outside.size() == 1 && outside[0]->succs.size() == 1) continue;

    Block* preheader = function.addBlock();
    std::vector<Instr*> merged;  // one for each phi of the header
    for (Instr* phi : header->instrs) {
      if (phi->op != Op::Phi) break;
      merged.push_back(function.append(preheader, Op::Phi, phi->ty));
    }
    for (Block* pred : outside) {
      auto edge = std::ranges::find(header->preds, pred) - header->preds.begin();
      std::vector<Instr*> values;
      for (size_t i = 0; i < merged.size(); ++i) values.push_back(header->instrs[i]->args[edge]);
      size_t next = 0;
      redirect(pred, header, preheader, [&](const Instr*) { return values[next++]; });
    }
    function.append(preheader, Op::Jump, ir::Ty::Void);
    connect(preheader, header);
    for (size_t i = 0; i < merged.size(); ++i) header->instrs[i]->args.push_back(merged[i]);
  }
  function.removeUnreachable();
}

// Whether running it is harmless even if the program would not have got there. Checks
// can have been removed because of a branch, so the operands must prove it.
bool canRunEarly(const Instr& instr, const std::vector<bool>& canBeNull) {
  // Comparing null is fine, but everything else reads the object.
  if (instr.op != Op::Eq && instr.op != Op::Select &&
      std::ranges::any_of(instr.args, [&](const Instr* arg) { return canBeNull[arg->id]; })) {
    return false;
  }
  switch (instr.op) {
    case Op::Div:
    case Op::Mod: return instr.args[1]->isConst() || instr.args[1]->op == Op::CheckNonZero;
    // Before its let statement a global contains null, and whatever reads through that
    // would be moved next. Its check has to come first.
    case Op::GlobalGet: return instr.ty != ir::Ty::Ref;
    // Harmless itself, but reading the string would be next.
    case Op::ByteString: return instr.args[0]->isConst() || instr.args[0]->op == Op::CheckChar;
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
      : dominators_(function), loops_(function, dominators_), kinds_(function) {
    findNulls(function);
  }

  void run() {
    // Inner loops first. What leaves an inner loop can then leave the outer one too.
    for (const auto& loop : loops_.all()) hoistFrom(*loop);
  }

 private:
  // A variable for a struct always has one. But where a merged object may be missing,
  // scalar replacement writes null for its fields, since the program tests before it reads.
  void findNulls(const ir::Function& function) {
    canBeNull_.resize(function.instrCount());
    bool changed = true;
    while (changed) {
      changed = false;
      for (const auto& block : function.blocks) {
        for (const Instr* instr : block->instrs) {
          if (canBeNull_[instr->id] || instr->ty != ir::Ty::Ref) continue;
          bool mergesNull = instr->op == Op::Phi && std::ranges::any_of(instr->args,
              [&](const Instr* arg) { return canBeNull_[arg->id]; });
          if (instr->isConst() || mergesNull) changed = canBeNull_[instr->id] = true;
        }
      }
    }
  }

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
      if (!isInvariant(loop, *instr) || !(canRunEarly(*instr, canBeNull_) || runsFirst)) {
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
  std::vector<bool> written_;    // by kind, in the current loop
  std::vector<bool> canBeNull_;  // by Instr::id
};

}  // namespace

void hoistInvariants(ir::Function& function) {
  addPreheaders(function);
  Hoister(function).run();
}

}  // namespace loonie::opt
