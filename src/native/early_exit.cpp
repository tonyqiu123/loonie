#include "native/early_exit.h"

#include <algorithm>
#include <unordered_map>

#include "native/intervals.h"

namespace loonie::native {
namespace {

constexpr size_t kMostCopied = 4;  // instructions of a return

bool needsFrame(const MInstr& instr) {
  switch (instr.op) {
    case MOp::Call:
    case MOp::Allocate:
    case MOp::LoadIncoming:
    case MOp::StoreOutgoing:
    case MOp::LoadSlot:
    case MOp::StoreSlot:
    case MOp::StoreVariable: return true;
    default: return false;
  }
}

bool needsFrame(const MBlock& block) {
  return std::ranges::any_of(block.instrs, [](const MInstr& instr) { return needsFrame(instr); });
}

// The blocks that no way from the start leads to through a frame.
std::vector<bool> findFrontBlocks(const std::vector<MBlock>& blocks) {
  std::vector<bool> front(blocks.size());
  for (size_t b = 0; b < blocks.size(); ++b) {
    const std::vector<int>& preds = blocks[b].preds;
    // A predecessor that comes later is not marked yet, so loops are left out.
    front[b] = preds.empty() == (b == 0) &&
               std::ranges::all_of(preds, [&](int pred) { return front[pred]; }) &&
               !needsFrame(blocks[b]);
  }
  return front;
}

// Those that have a way to a return without a frame.
std::vector<bool> findEarlyBlocks(const std::vector<MBlock>& blocks) {
  std::vector<bool> early = findFrontBlocks(blocks);
  for (size_t b = blocks.size(); b-- > 0;) {
    bool returns = blocks[b].instrs.back().op == MOp::Return;
    bool leadsToReturn =
        std::ranges::any_of(blocks[b].succs, [&](int succ) { return early[succ]; });
    if (!returns && !leadsToReturn) early[b] = false;
  }
  return early;
}

template <typename Rename>
void renameUses(MInstr& instr, const Rename& rename) {
  for (Reg* reg : {&instr.a, &instr.b, &instr.c, &instr.d}) rename(*reg);
  for (Reg& reg : instr.keepAlive) rename(reg);
}

// Puts a copy of block `b`, which returns, at the end of its predecessor number `edge`, in
// place of the jump.
void returnInstead(MFunction& function, int b, size_t edge) {
  MBlock& block = function.blocks[b];
  MBlock& pred = function.blocks[block.preds[edge]];
  std::unordered_map<Reg, Reg> copyOf;
  auto rename = [&](Reg& reg) {
    if (auto found = copyOf.find(reg); found != copyOf.end()) reg = found->second;
  };
  for (MPhi& phi : block.phis) {
    copyOf[phi.def] = phi.args[edge];
    phi.args.erase(phi.args.begin() + edge);
  }
  pred.instrs.pop_back();
  for (MInstr copy : block.instrs) {
    renameUses(copy, rename);
    if (copy.def >= kFirstVirtual) {
      Reg def = function.newRegister(function.floatRegister(copy.def),
                                     function.isRef[copy.def - kFirstVirtual],
                                     function.holdsPair(copy.def));
      copyOf[copy.def] = def;
      copy.def = def;
    }
    // A check has code of its own for its error, which is named after the position.
    if (copy.position >= 0) {
      function.positions.push_back(function.positions[copy.position]);
      copy.position = static_cast<int>(function.positions.size()) - 1;
    }
    pred.instrs.push_back(std::move(copy));
  }
  pred.succs.clear();
  block.preds.erase(block.preds.begin() + edge);
}

// Often all ways through a function end in the same block, so that some of them come from a
// frame and others do not. The others get a return of their own if it is short.
void separateReturns(MFunction& function) {
  std::vector<bool> front = findFrontBlocks(function.blocks);
  for (size_t b = 0; b < function.blocks.size(); ++b) {
    const MBlock& block = function.blocks[b];
    bool isShort = block.instrs.size() <= kMostCopied && !needsFrame(block);
    if (front[b] || block.instrs.back().op != MOp::Return || !isShort) continue;
    for (size_t edge = block.preds.size(); edge-- > 0;) {
      int pred = block.preds[edge];
      bool onlyJumps = function.blocks[pred].succs.size() == 1;
      if (front[pred] && onlyJumps) returnInstead(function, static_cast<int>(b), edge);
    }
  }
}

}  // namespace

void separateEarlyExit(MFunction& function) {
  std::vector<MBlock>& blocks = function.blocks;
  // Without calls there is no frame to avoid.
  bool hasFrame = std::ranges::any_of(blocks, [](const MBlock& b) { return needsFrame(b); });
  if (!hasFrame) return;
  separateReturns(function);
  std::vector<bool> early = findEarlyBlocks(blocks);
  if (!early[0]) return;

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
    for (MInstr& instr : blocks[b].instrs) renameUses(instr, rename);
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
