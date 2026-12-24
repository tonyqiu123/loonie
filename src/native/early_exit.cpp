#include "native/early_exit.h"

#include <algorithm>
#include <unordered_map>

#include "native/intervals.h"

namespace loonie::native {
namespace {

bool needsFrame(const MInstr& instr) {
  switch (instr.op) {
    case MOp::Call:
    case MOp::Allocate:
    case MOp::LoadIncoming:
    case MOp::StoreOutgoing:
    case MOp::LoadSlot:
    case MOp::StoreSlot: return true;
    default: return false;
  }
}

bool needsFrame(const MBlock& block) {
  return std::ranges::any_of(block.instrs, [](const MInstr& instr) { return needsFrame(instr); });
}

// The blocks that no way from the start leads to through a frame, and that have a way to a
// return without one.
std::vector<bool> findEarlyBlocks(const std::vector<MBlock>& blocks) {
  std::vector<bool> early(blocks.size());
  auto isEarly = [&](int b) { return early[b]; };
  for (size_t b = 0; b < blocks.size(); ++b) {
    const std::vector<int>& preds = blocks[b].preds;
    // A predecessor that comes later is not marked yet, so loops are left out.
    early[b] = preds.empty() == (b == 0) && std::ranges::all_of(preds, isEarly) &&
               !needsFrame(blocks[b]);
  }
  for (size_t b = blocks.size(); b-- > 0;) {
    bool returns = blocks[b].instrs.back().op == MOp::Return;
    if (!returns && std::ranges::none_of(blocks[b].succs, isEarly)) early[b] = false;
  }
  return early;
}

}  // namespace

void separateEarlyExit(MFunction& function) {
  std::vector<MBlock>& blocks = function.blocks;
  std::vector<bool> early = findEarlyBlocks(blocks);
  if (!early[0]) return;
  // Without calls there is no frame to avoid.
  bool hasFrame = std::ranges::any_of(blocks, [](const MBlock& b) { return needsFrame(b); });
  if (!hasFrame) return;

  std::unordered_map<Reg, Reg> later;  // the second register of a value
  auto rename = [&](Reg& reg) {
    if (auto found = later.find(reg); found != later.end()) reg = found->second;
  };
  std::vector<std::pair<size_t, std::vector<MInstr>>> moves;  // for the starts of blocks
  Liveness live = analyzeLiveness(function);
  for (size_t b = 0; b < blocks.size(); ++b) {
    blocks[b].isBeforeFrame = early[b];
    // An early block with one successor leads to a return, so every way out of them starts
    // at a branch, and the block that it leads to has no other predecessor.
    if (early[b] || !early[blocks[b].preds[0]]) continue;
    auto& [block, copies] = moves.emplace_back(b, std::vector<MInstr>());
    for (Reg reg : live.liveIn[b]) {
      auto [second, isNew] = later.try_emplace(reg, kNoReg);
      if (isNew) {
        second->second = function.newRegister(function.floatRegister(reg),
                                              function.isRef[reg - kFirstVirtual],
                                              function.holdsPair(reg));
      }
      copies.push_back({.op = MOp::Move, .def = second->second, .a = reg,
                        .isPair = function.holdsPair(reg), .from = blocks[b].instrs[0].from});
    }
  }
  for (size_t b = 0; b < blocks.size(); ++b) {
    if (early[b]) continue;
    for (MInstr& instr : blocks[b].instrs) {
      for (Reg* reg : {&instr.a, &instr.b, &instr.c, &instr.d}) rename(*reg);
      for (Reg& reg : instr.keepAlive) rename(reg);
    }
    for (MPhi& phi : blocks[b].phis) {
      for (size_t p = 0; p < phi.args.size(); ++p) {
        if (!early[blocks[b].preds[p]]) rename(phi.args[p]);
      }
    }
  }
  for (auto& [b, copies] : moves) {
    blocks[b].instrs.insert(blocks[b].instrs.begin(), copies.begin(), copies.end());
  }
}

void checkEarlyExit(MFunction& function) {
  auto isSaved = [&](Reg reg) { return reg != kNoReg && (function.savedRegisters & maskOf(reg)); };
  bool isFine = std::ranges::all_of(function.blocks, [&](const MBlock& block) {
    return !block.isBeforeFrame || std::ranges::none_of(block.instrs, [&](const MInstr& instr) {
      return needsFrame(instr) || isSaved(instr.def) || isSaved(instr.a) || isSaved(instr.b) ||
             isSaved(instr.c) || isSaved(instr.d);
    });
  });
  if (isFine) return;
  for (MBlock& block : function.blocks) block.isBeforeFrame = false;
}

}  // namespace loonie::native
