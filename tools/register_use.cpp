#include "register_use.h"

#include <bitset>

namespace loonie {
namespace {

using RegisterSet = std::bitset<256>;

void addOperands(const Proto& proto, const Program& program, size_t index, RegisterUse& use) {
  Instr in = proto.code[index];
  Reg fields[] = {in.a(), in.b(), in.c()};
  int position = 0;
  for (char kind : opOperands(in.op())) {
    Reg reg = fields[position++];
    if (kind == 'w') use.writes.push_back(reg);
    if (kind == 'r' && reg != kNoReg) use.reads.push_back(reg);
  }
  // Two instructions do more than their operands say.
  if (in.op() == Op::FOR_LOOP) use.writes.push_back(in.a());
  if (in.op() == Op::CLOSURE) {
    for (const Capture& capture : program.functions[in.bx()]->captures) {
      // A local function that calls itself captures the register it is written to.
      if (capture.fromRegister && capture.index != in.a()) use.reads.push_back(capture.index);
    }
  }
}

bool comparesAndJumps(Op op) {
  return op == Op::JUMP_LT_I || op == Op::JUMP_LE_I || op == Op::JUMP_EQ_I ||
         op == Op::JUMP_LT_F || op == Op::JUMP_LE_F || op == Op::FOR_LOOP;
}

}  // namespace

std::vector<RegisterUse> registerUse(const Proto& proto, const Program& program) {
  const size_t count = proto.code.size();
  std::vector<RegisterUse> uses(count);
  // The result of a call arrives after its arguments are read, and those are in
  // the ARGS words behind it. So for liveness the last of them does the writing.
  std::vector<RegisterSet> reads(count), writes(count);
  for (size_t i = 0; i < count; ++i) {
    addOperands(proto, program, i, uses[i]);
    for (Reg reg : uses[i].reads) reads[i].set(reg);
    size_t last = i;
    while (last + 1 < count && proto.code[last + 1].op() == Op::ARGS) ++last;
    for (Reg reg : uses[i].writes) writes[last].set(reg);
  }

  // The usual backward analysis: needed before = read here, or needed after and
  // not written here. Loops need more than one round.
  std::vector<RegisterSet> before(count + 1), after(count);
  bool changed = true;
  while (changed) {
    changed = false;
    for (size_t i = count; i-- > 0;) {
      Instr in = proto.code[i];
      RegisterSet needed;
      if (in.isJump()) needed |= before[i + 1 + in.distance()];
      if (in.op() != Op::JUMP && in.op() != Op::RETURN && in.op() != Op::RETURN_VOID) {
        needed |= before[i + 1];
      }
      if (comparesAndJumps(in.op())) needed |= before[i + 2];
      after[i] = needed;
      needed = reads[i] | (needed & ~writes[i]);
      if (needed != before[i]) {
        before[i] = needed;
        changed = true;
      }
    }
  }
  for (size_t i = 0; i < count; ++i) {
    for (int reg = 0; reg < proto.registerCount; ++reg) {
      if (after[i][reg]) uses[i].liveAfter.push_back(static_cast<Reg>(reg));
    }
  }
  return uses;
}

}  // namespace loonie
