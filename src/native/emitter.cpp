#include "native/emitter.h"

#include <algorithm>

#include "native/emit.h"

namespace loonie::native {

Emitter::Emitter(const MFunction& function, const Target& target)
    : function_(function), target_(target) {
  for (Reg reg : target.allocatable) {
    if (function.savedRegisters & maskOf(reg)) saved_.push_back(reg);
  }
  frameBytes_ = (savedOffset(saved_.size()) + 15) & ~15;  // both processors want 16
  hasFrame_ = frameBytes_ > 0;
  for (const MBlock& block : function.blocks) {
    for (const MInstr& instr : block.instrs) {
      hasFrame_ |= instr.op == MOp::Call || instr.op == MOp::Allocate ||
                   instr.op == MOp::LoadIncoming;
    }
  }
}

std::vector<ir::Line> Emitter::run() {
  findJumpTargets();
  label(target_.symbolPrefix() + function_.symbol);
  int count = static_cast<int>(function_.blocks.size());
  for (int b = 0; b < count; ++b) {
    if (isSkipped(b)) continue;
    const MBlock& block = function_.blocks[b];
    label(blockLabel(b));
    next_ = b + 1;
    while (next_ < count && isSkipped(next_)) ++next_;
    bool isInFrame = hasFrame_ && !block.isBeforeFrame;
    frame_ = isInFrame && !makesFrame(b) ? ir::Frame::Linked : ir::Frame::None;
    if (b > 0) from_ = block.instrs[0].from;
    if (makesFrame(b)) prologue();
    for (size_t i = 0; i < block.instrs.size(); ++i) {
      from_ = block.instrs[i].from;
      if (i + 1 < block.instrs.size() && emitJoined(block.instrs[i], block.instrs[i + 1])) {
        ++i;
      } else {
        emitAny(block.instrs[i]);
      }
    }
  }
  emitColdParts();
  return std::move(lines_);
}

void Emitter::emitColdParts() {
  frame_ = ir::Frame::Linked;
  for (const MInstr* instr : allocations_) {
    from_ = function_.positions[instr->position];
    label(local("empty", instr->position));
    emit({.op = MOp::MoveImm, .def = target_.intArgs[0], .imm = instr->imm});
    emit({.op = MOp::MoveImm, .def = target_.intArgs[1], .imm = instr->constant});
    emit({.op = MOp::Call, .symbol = std::string(info(runtime::Fn::Allocate).symbol)});
    label(siteLabel(function_, instr->position, target_));
    jumpTo(local("allocated", instr->position));
  }
  for (auto [guard, frame] : guards_) {
    from_ = function_.positions[guard->position];
    label(local("fail", guard->position));
    frame_ = frame;
    if (frame_ == ir::Frame::None) linkFrame();
    fail(*guard);
    label(siteLabel(function_, guard->position, target_));
  }
}

std::string Emitter::local(std::string_view kind, int number) const {
  return std::format("{}{}_{}_{}", target_.system == Target::System::MacOS ? "L" : ".L", kind,
                     function_.source->index, number);
}

// The first block does, or the ones behind the blocks that do without.
bool Emitter::makesFrame(int block) const {
  const MBlock& here = function_.blocks[block];
  if (!hasFrame_ || here.isBeforeFrame) return false;
  return block == 0 || std::ranges::any_of(here.preds, [&](int pred) {
    return function_.blocks[pred].isBeforeFrame;
  });
}

bool Emitter::isOnlyJump(int block) const {
  const auto& instrs = function_.blocks[block].instrs;
  return instrs.size() == 1 && instrs[0].op == MOp::Jump && !makesFrame(block);
}

// Jumps to a block that only jumps on go straight to its target.
void Emitter::findJumpTargets() {
  int count = static_cast<int>(function_.blocks.size());
  finalTarget_.resize(count);
  for (int b = 0; b < count; ++b) {
    int target = b;
    // The limit is for `while true {}`, which jumps in circles.
    for (int steps = 0; steps < count && isOnlyJump(target); ++steps) {
      target = function_.blocks[target].instrs[0].target;
    }
    finalTarget_[b] = target;
  }
}

void Emitter::jump(int block) {
  block = finalTarget_[block];
  if (block != next_) jumpTo(blockLabel(block));
}

void Emitter::emitAny(const MInstr& instr) {
  switch (instr.op) {
    case MOp::Call:
      emit(instr);
      return label(siteLabel(function_, instr.position, target_));
    case MOp::Allocate:
      allocations_.push_back(&instr);
      allocate(instr, local("empty", instr.position));
      return label(local("allocated", instr.position));
    case MOp::Guard:
      guards_.push_back({&instr, frame_});
      return branchIf(negate(instr.cond), instr, local("fail", instr.position));
    case MOp::Jump: return jump(instr.target);
    case MOp::Branch: {
      int yes = finalTarget_[instr.target];
      int no = finalTarget_[instr.otherwise];
      if (yes == no) return jump(yes);
      if (yes == next_) return branchIf(negate(instr.cond), instr, blockLabel(no));
      branchIf(instr.cond, instr, blockLabel(yes));
      return jump(no);
    }
    default: return emit(instr);
  }
}

}  // namespace loonie::native
