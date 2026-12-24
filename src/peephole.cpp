#include "peephole.h"

namespace loonie {
namespace {

// What a rule did to a pair of neighbours. It may also have rewritten them.
enum class Result { NoMatch, KeepBoth, DropFirst, DropSecond };

// Every rule below removes a write to a temporary register. That is safe
// because the instruction that uses a temporary is its last reader (see
// Proto::isTemporary), so nobody can miss the value.

// LOAD_INT t, 1; ADD_I x, y, t   becomes   ADD_INT x, y, 1
Result addSmallConstant(const Proto& proto, Instr& first, Instr& second) {
  if (first.op() != Op::LOAD_INT || !proto.isTemporary[first.a()]) return Result::NoMatch;
  Reg constant = first.a();
  int amount = first.sbx();
  Reg other = second.b();
  if (second.op() == Op::ADD_I && second.b() == constant) {
    other = second.c();
  } else if (second.op() == Op::SUB_I && second.c() == constant) {
    amount = -amount;
  } else if (second.op() != Op::ADD_I || second.c() != constant) {
    return Result::NoMatch;
  }
  if (amount != static_cast<int8_t>(amount)) return Result::NoMatch;
  second = Instr::abc(Op::ADD_INT, second.a(), other, amount);
  return Result::DropFirst;
}

// LT_I t, x, y; JUMP_IF_FALSE t, L   becomes   JUMP_LT_I x, y, 0; JUMP L
// Still two words, but the VM handles them in one step.
Result fuseCompareAndJump(const Proto& proto, Instr& first, Instr& second) {
  if (second.op() != Op::JUMP_IF_FALSE && second.op() != Op::JUMP_IF_TRUE) return Result::NoMatch;
  if (first.a() != second.a() || !proto.isTemporary[first.a()]) return Result::NoMatch;
  Op fused;
  switch (first.op()) {
    case Op::LT_I: fused = Op::JUMP_LT_I; break;
    case Op::LE_I: fused = Op::JUMP_LE_I; break;
    case Op::EQ_I: fused = Op::JUMP_EQ_I; break;
    case Op::LT_F: fused = Op::JUMP_LT_F; break;
    case Op::LE_F: fused = Op::JUMP_LE_F; break;
    default: return Result::NoMatch;
  }
  first = Instr::abc(fused, first.b(), first.c(), second.op() == Op::JUMP_IF_TRUE);
  second = Instr::jump(second.distance());
  return Result::KeepBoth;
}

// ADD_I t, x, y; MOVE z, t   becomes   ADD_I z, x, y
Result writeToFinalRegister(const Proto& proto, Instr& first, Instr& second) {
  if (second.op() != Op::MOVE || !opOperands(first.op()).starts_with('w')) return Result::NoMatch;
  if (first.a() != second.b() || !proto.isTemporary[first.a()]) return Result::NoMatch;
  first = Instr::abc(first.op(), second.a(), first.b(), first.c());
  return Result::DropSecond;
}

constexpr auto kRules = {addSmallConstant, fuseCompareAndJump, writeToFinalRegister};

// These run or skip the JUMP right after them.
bool controlsNextJump(Op op) {
  switch (op) {
    case Op::JUMP_LT_I:
    case Op::JUMP_LE_I:
    case Op::JUMP_EQ_I:
    case Op::JUMP_LT_F:
    case Op::JUMP_LE_F:
    case Op::FOR_LOOP: return true;
    default: return false;
  }
}

// Marks jumps to the next instruction, and code after a return or an unconditional jump, up
// to the next place that some jump leads to.
void dropUseless(const std::vector<Instr>& code, const std::vector<bool>& isTarget,
                     std::vector<bool>& drop) {
  bool reachable = true;
  for (size_t i = 0; i < code.size(); ++i) {
    if (isTarget[i]) reachable = true;
    if (!reachable) drop[i] = true;
    Op op = code[i].op();
    if (reachable && op == Op::SWITCH) {  // it can run any of the jumps behind it
      i += code[i].b();
      reachable = false;
      continue;
    }
    if (i > 0 && controlsNextJump(code[i - 1].op())) continue;
    if (code[i].isJump() && code[i].distance() == 0) {
      drop[i] = true;
    } else if (op == Op::RETURN || op == Op::RETURN_VOID || op == Op::JUMP) {
      reachable = false;
    }
  }
}

// Removes the marked instructions and corrects the distance of every jump.
void compact(Proto& proto, const std::vector<bool>& drop) {
  std::vector<int> newIndex(proto.code.size() + 1);
  for (size_t i = 0; i < proto.code.size(); ++i) newIndex[i + 1] = newIndex[i] + !drop[i];

  std::vector<Instr> code;
  std::vector<Loc> locs;
  for (size_t i = 0; i < proto.code.size(); ++i) {
    if (drop[i]) continue;
    Instr instr = proto.code[i];
    if (instr.isJump()) {
      size_t target = i + 1 + instr.distance();
      instr = instr.withDistance(newIndex[target] - (newIndex[i] + 1));
    }
    code.push_back(instr);
    locs.push_back(proto.locs[i]);
  }
  proto.code = std::move(code);
  proto.locs = std::move(locs);
}

bool runOnce(Proto& proto) {
  auto& code = proto.code;
  std::vector<bool> isTarget(code.size() + 1);
  for (size_t i = 0; i < code.size(); ++i) {
    if (code[i].isJump()) isTarget[i + 1 + code[i].distance()] = true;
  }

  bool changed = false;
  std::vector<bool> drop(code.size());
  for (size_t i = 0; i + 1 < code.size(); ++i) {
    // If a jump lands on the second instruction, the first may not have run.
    if (drop[i] || isTarget[i + 1]) continue;
    for (auto rule : kRules) {
      Result result = rule(proto, code[i], code[i + 1]);
      if (result == Result::NoMatch) continue;
      changed = true;
      if (result == Result::DropFirst) drop[i] = true;
      if (result == Result::DropSecond) drop[i + 1] = true;
      break;
    }
  }
  dropUseless(code, isTarget, drop);
  for (bool dropped : drop) changed |= dropped;
  if (changed) compact(proto, drop);
  return changed;
}

}  // namespace

// One rewrite can make room for another, so repeat until nothing changes.
void runPeephole(Proto& proto) {
  while (runOnce(proto)) {
  }
}

}  // namespace loonie
