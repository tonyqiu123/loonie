#include "native/dead_moves.h"

#include <algorithm>
#include <utility>

namespace loonie::native {
namespace {

// Whether an instruction does nothing except write its result.
bool isMove(const MInstr& instr) {
  switch (instr.op) {
    case MOp::Move:
    case MOp::MoveImm:
    case MOp::Address:
    case MOp::LoadSlot: return true;
    default: return false;
  }
}

RegMask maskOfAny(Reg reg) { return reg == kNoReg ? 0 : maskOf(reg); }

bool isDead(const MInstr& instr, RegMask readLater) {
  return isMove(instr) && !(readLater & maskOf(instr.def));
}

// The registers that are read from here on, seen from in front of `instr`. `readLater` is the
// same from behind it.
RegMask step(const MInstr& instr, RegMask readLater) {
  // What only a dead move reads is dead, too.
  if (isDead(instr, readLater)) return readLater;
  RegMask read = instr.uses;
  for (Reg reg : {instr.a, instr.b, instr.c, instr.d}) read |= maskOfAny(reg);
  return (readLater & ~instr.clobbers & ~maskOfAny(instr.def)) | read;
}

}  // namespace

void removeDeadMoves(MFunction& function) {
  std::vector<MBlock>& blocks = function.blocks;
  std::vector<RegMask> readFrom(blocks.size());  // by block, from its start on
  auto readBehind = [&](const MBlock& block) {
    RegMask read = 0;
    for (int succ : block.succs) read |= readFrom[succ];
    return read;
  };
  bool changed = true;
  while (changed) {
    changed = false;
    for (size_t b = blocks.size(); b-- > 0;) {
      RegMask read = readBehind(blocks[b]);
      for (size_t i = blocks[b].instrs.size(); i-- > 0;) read = step(blocks[b].instrs[i], read);
      changed |= read != readFrom[b];
      readFrom[b] = read;
    }
  }
  for (MBlock& block : blocks) {
    std::vector<MInstr> kept;  // last one first
    RegMask read = readBehind(block);
    for (size_t i = block.instrs.size(); i-- > 0;) {
      MInstr& instr = block.instrs[i];
      RegMask before = step(instr, read);
      if (!isDead(instr, read)) kept.push_back(std::move(instr));
      read = before;
    }
    std::ranges::reverse(kept);
    block.instrs = std::move(kept);
  }
}

}  // namespace loonie::native
