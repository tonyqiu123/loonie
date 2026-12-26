// The x86-64 back end: registers, calling convention and instructions, in the syntax
// that names the destination first.
#include <algorithm>
#include <array>
#include <format>
#include <stdexcept>

#include "native/emit.h"
#include "native/emitter.h"
#include "native/layout.h"
#include "native/x64_places.h"

namespace loonie::native {
namespace {

enum : Reg { rax, rcx, rdx, rbx, rsp, rbp, rsi, rdi, r8, r9, r10, r11, r12, r13, r14, r15 };

// The last scratch register is needed only by a store with three operands in stack
// slots. Everywhere else, this file can use it. The same goes for the second float one:
// it is free unless both operands are in slots.
constexpr Reg kHelper = r9;
constexpr Reg kFloatHelper = kFirstFloat + 15;

Target makeX64(Target::System system) {
  Target target{.arch = Target::Arch::X64, .system = system};
  target.allocatable = {rax, rcx, rdx, rsi, rdi, r8, rbx, r12, r13, r14, r15};
  for (Reg reg = 0; reg <= 13; ++reg) target.allocatable.push_back(kFirstFloat + reg);
  // The System V convention passes a sixth argument in r9. No function of the runtime
  // has that many, and compiled functions only have to agree with each other.
  target.intArgs = {rdi, rsi, rdx, rcx, r8};
  for (Reg reg = 0; reg <= 7; ++reg) target.floatArgs.push_back(kFirstFloat + reg);
  target.intResult = rax;
  target.floatResult = kFirstFloat;
  for (Reg reg : target.allocatable) {
    bool saved = reg == rbx || (reg >= r12 && reg <= r15);
    if (!saved) target.callerSaved |= maskOf(reg);
  }
  target.closure = rax;
  target.scratch = {r10, r11, kHelper};
  target.floatScratch = {kFirstFloat + 14, kFloatHelper, kNoReg};
  target.wide = {.low = rax, .high = rdx};
  target.shiftCount = rcx;
  target.resultIsFirstOperand = true;
  return target;
}

std::string name(Reg reg) {
  constexpr const char* names[] = {"rax", "rcx", "rdx", "rbx", "rsp", "rbp", "rsi", "rdi"};
  if (reg >= kFirstFloat) return std::format("xmm{}", reg - kFirstFloat);
  return reg < r8 ? names[reg] : std::format("r{}", reg);
}

// The low 32 bits. Writing them clears the high ones, and the code is shorter.
std::string name32(Reg reg) {
  return reg < r8 ? "e" + name(reg).substr(1) : name(reg) + "d";
}

std::string name8(Reg reg) {
  if (reg >= r8) return name(reg) + "b";
  if (reg <= rbx) return std::string{name(reg)[1], 'l'};
  return name(reg).substr(1) + "l";
}

bool fits32(int64_t value) { return value == static_cast<int32_t>(value); }

// How to test a condition after a compare. A float comparison with a NaN sets the flags
// for "below" and "equal", so the comparisons that must be false for it ask for
// "above", with the operands turned around.
struct Test {
  const char* code;
  bool swap = false;
};

Test testFor(Cond cond) {
  switch (cond) {
    case Cond::Equal: return {"e"};
    case Cond::NotEqual: return {"ne"};
    case Cond::Less: return {"l"};
    case Cond::LessEqual: return {"le"};
    case Cond::Greater: return {"g"};
    case Cond::GreaterEqual: return {"ge"};
    case Cond::Below: return {"b"};
    case Cond::AboveEqual: return {"ae"};
    case Cond::FLess: return {"a", true};
    case Cond::FNotLess: return {"be", true};
    case Cond::FLessEqual: return {"ae", true};
    case Cond::FNotLessEqual: return {"b", true};
    case Cond::FEqual:  // these two also have to look at the parity flag, which marks a NaN
    case Cond::FNotEqual: break;
  }
  return {"e"};
}

class X64Emitter : public Emitter {
 public:
  using Emitter::Emitter;

 private:
  // --- Frame ---

  void linkFrame() override {
    line("push rbp");
    frame_ = ir::Frame::Saved;
    line("mov rbp, rsp");
    frame_ = ir::Frame::Linked;
  }

  void prologue() override {
    linkFrame();
    // Touch every page on the way down, so that a large frame cannot jump over the
    // guard page at the end of the stack.
    int64_t left = frameBytes_;
    for (; left > 4096; left -= 4096) {
      line("sub rsp, 4096");
      line("mov qword ptr [rsp], 0");
    }
    if (left > 0) line("sub rsp, {}", left);
    for (size_t i = 0; i < saved_.size(); ++i) {
      line("mov qword ptr [rsp + {}], {}", savedOffset(i), name(saved_[i]));
    }
  }

  void epilogue() {
    if (frame_ != ir::Frame::None) {
      for (size_t i = 0; i < saved_.size(); ++i) {
        line("mov {}, qword ptr [rsp + {}]", name(saved_[i]), savedOffset(i));
      }
      line("{}", frameBytes_ > 0 ? "leave" : "pop rbp");
      frame_ = ir::Frame::None;
    }
    line("ret");
  }

  // --- Moves ---

  static bool isFloat(Reg reg) { return reg >= kFirstFloat; }

  void move(Reg to, Reg from) {
    if (to != from) line("{} {}, {}", isFloat(to) ? "movapd" : "mov", name(to), name(from));
  }

  // Two floats at a time. The place need not be a multiple of 16.
  void loadPair(Reg to, const std::string& place) {
    line("movupd {}, xmmword ptr {}", name(to), place);
  }
  void storePair(const std::string& place, Reg from) {
    line("movupd xmmword ptr {}, {}", place, name(from));
  }

  void load(Reg to, const std::string& place) {
    line("{} {}, qword ptr {}", isFloat(to) ? "movsd" : "mov", name(to), place);
  }
  void store(const std::string& place, Reg from) {
    line("{} qword ptr {}, {}", isFloat(from) ? "movsd" : "mov", place, name(from));
  }

  void immediate(Reg to, int64_t value) {
    if (value == 0) {
      line("xor {0}, {0}", name32(to));
    } else if (value == static_cast<uint32_t>(value)) {
      line("mov {}, {}", name32(to), value);
    } else {
      line("{} {}, {}", fits32(value) ? "mov" : "movabs", name(to), value);
    }
  }

  void moveImmediate(Reg to, int64_t value) {
    if (!isFloat(to)) return immediate(to, value);
    if (value == 0) return line("xorpd {0}, {0}", name(to));
    immediate(kHelper, value);
    line("movq {}, {}", name(to), name(kHelper));
  }

  static std::string plus(int64_t offset) {
    return offset < 0 ? std::format(" - {}", -offset) : std::format(" + {}", offset);
  }
  // The operand of a load or store. `scale` is the size of the items that b counts.
  std::string place(const MInstr& instr, int scale) const {
    if (instr.b == kNoReg) return std::format("[{}{}]", name(instr.a), plus(instr.imm));
    std::string distance = instr.imm == 0 ? "" : plus(instr.imm);
    return std::format("[{} + {}*{}{}]", name(instr.a), name(instr.b), scale, distance);
  }
  std::string onStack(int64_t offset) const { return std::format("[rsp + {}]", offset); }
  std::string staticPlace(const MInstr& instr) const {
    return std::format("[rip + {}{}{}]", target_.symbolPrefix(), instr.symbol, plus(instr.imm));
  }

  // --- Arithmetic ---

  std::string second(const MInstr& instr) const {
    return instr.b == kNoReg ? std::to_string(instr.imm) : name(instr.b);
  }

  // These instructions overwrite their first operand.
  void two(std::string_view op, const MInstr& instr, bool operandsSwap) {
    if (instr.def != instr.b || instr.def == instr.a) {
      move(instr.def, instr.a);
      return line("{} {}, {}", op, name(instr.def), second(instr));
    }
    if (operandsSwap) return line("{} {}, {}", op, name(instr.def), name(instr.a));
    Reg helper = isFloat(instr.def) ? kFloatHelper : kHelper;
    move(helper, instr.a);
    line("{} {}, {}", op, name(helper), name(instr.b));
    move(instr.def, helper);
  }

  void add(const MInstr& instr) {
    if (instr.bIsShifted) {
      return line("lea {}, [{} + {}*{}]", name(instr.def), name(instr.a), name(instr.b),
                  1 << instr.imm);
    }
    if (instr.def == instr.a || instr.def == instr.b) return two("add", instr, true);
    if (instr.b != kNoReg) {
      return line("lea {}, [{} + {}]", name(instr.def), name(instr.a), name(instr.b));
    }
    line("lea {}, [{}{}]", name(instr.def), name(instr.a), plus(instr.imm));
  }

  void multiply(const MInstr& instr) {
    if (instr.b != kNoReg) return two("imul", instr, true);
    line("imul {}, {}, {}", name(instr.def), name(instr.a), instr.imm);
  }

  // The dividend is in rax. Dividing the smallest int by -1 traps, so -1 is special
  // unless the divisor is known to be something else.
  void divide(const MInstr& instr) {
    Reg divisor = instr.b;
    if (divisor == rdx) move(divisor = kHelper, rdx);
    std::string end;
    if (!instr.divisorIsNotMinusOne) {
      std::string normal = newLabel();
      end = newLabel();
      line("cmp {}, -1", name(divisor));
      line("jne {}", normal);
      line("neg rax");
      line("xor edx, edx");
      line("jmp {}", end);
      label(normal);
    }
    line("cqo");
    line("idiv {}", name(divisor));
    if (!end.empty()) label(end);
  }

  void shift(std::string_view op, const MInstr& instr) {
    if (instr.b == kNoReg) return two(op, instr, false);
    // The count is in rcx, which can also be where the result goes.
    Reg to = instr.def == rcx ? kHelper : instr.def;
    move(to, instr.a);
    line("{} {}, cl", op, name(to));
    move(instr.def, to);
  }

  // For instructions that write only half of a float register: the processor waits for whatever
  // wrote the other half. If that was the last round of a loop, no round can start early.
  void forgetOldValue(Reg reg) { line("xorpd {0}, {0}", name(reg)); }

  void negateFloat(const MInstr& instr) {
    move(instr.def, instr.a);
    moveImmediate(kFloatHelper, std::bit_cast<int64_t>(-0.0));
    if (instr.isPair) line("unpcklpd {0}, {0}", name(kFloatHelper));
    line("xorpd {}, {}", name(instr.def), name(kFloatHelper));
  }

  // The same calculation for a float, or for two at a time.
  void floats(std::string_view op, const MInstr& instr, bool operandsSwap) {
    two(std::format("{}{}", op, instr.isPair ? "pd" : "sd"), instr, operandsSwap);
  }

  void makePair(const MInstr& instr) {
    if (isFloat(instr.a)) return two("unpcklpd", instr, false);
    line("movq {}, {}", name(instr.def), name(instr.a));
    if (instr.a == instr.b) return line("punpcklqdq {0}, {0}", name(instr.def));
    line("movq {}, {}", name(kFloatHelper), name(instr.b));
    line("punpcklqdq {}, {}", name(instr.def), name(kFloatHelper));
  }

  void addHalves(const MInstr& instr) {
    move(kFloatHelper, instr.a);
    if (!isFloat(instr.def)) {
      line("punpckhqdq {0}, {0}", name(kFloatHelper));
      line("paddq {}, {}", name(kFloatHelper), name(instr.a));
      return line("movq {}, {}", name(instr.def), name(kFloatHelper));
    }
    line("unpckhpd {0}, {0}", name(kFloatHelper));
    move(instr.def, instr.a);
    line("addsd {}, {}", name(instr.def), name(kFloatHelper));
  }

  // Of floats. SSE2 cannot compare ints of 64 bits, and the optimizer knows that.
  void comparePairs(const MInstr& instr) {
    switch (instr.cond) {
      case Cond::FLess: return two("cmpltpd", instr, false);
      case Cond::FLessEqual: return two("cmplepd", instr, false);
      case Cond::FEqual: return two("cmpeqpd", instr, true);
      default: throw std::logic_error("no comparison of pairs");
    }
  }

  // maxpd and minpd give their second operand if one is NaN, or if both are zeros.
  void bestOfPairs(const MInstr& instr) {
    if (instr.cond != Cond::FLess) throw std::logic_error("no comparison of pairs");
    two(instr.op == MOp::PairMax ? "maxpd" : "minpd", instr, false);
  }

  // The same byte sixteen times.
  void spreadByte(const MInstr& instr) {
    std::string to = name(instr.def);
    line("movd {}, {}", to, name32(instr.a));
    line("punpcklbw {0}, {0}", to);
    line("punpcklwd {0}, {0}", to);
    line("pshufd {0}, {0}, 0", to);
  }

  void bytesNotAbove(const MInstr& instr) {
    // There is only a comparison with a sign. But a <= b if a is the smaller one of both. If both
    // come from stack slots, b is in the helper already.
    Reg other = instr.b == kFloatHelper ? instr.a : instr.b;
    if (other == instr.b) move(kFloatHelper, instr.a);
    line("pminub {}, {}", name(kFloatHelper), name(other));
    line("pcmpeqb {}, {}", name(kFloatHelper), name(instr.a));
    move(instr.def, kFloatHelper);
  }

  void flipBytes(const MInstr& instr) {
    line("pcmpeqd {0}, {0}", name(kFloatHelper));  // all ones
    line("pxor {}, {}", name(kFloatHelper), name(instr.a));
    move(instr.def, kFloatHelper);
  }

  void countBytes(const MInstr& instr) {
    // Adds up the bytes of each half. The sum of both is 255 times the number that is wanted,
    // and with 255 more, a shift divides that, as the number is not above 16.
    line("pxor {0}, {0}", name(kFloatHelper));
    line("psadbw {}, {}", name(kFloatHelper), name(instr.a));
    line("movq {}, {}", name(instr.def), name(kFloatHelper));
    line("punpckhqdq {0}, {0}", name(kFloatHelper));
    line("movq {}, {}", name(kHelper), name(kFloatHelper));
    line("lea {0}, [{0} + {1} + 255]", name(instr.def), name(kHelper));
    line("shr {}, 8", name(instr.def));
  }

  // --- Comparisons ---

  void compare(const MInstr& instr, bool swap = false) {
    if (isFloat(instr.a)) {
      return line("ucomisd {}, {}", name(swap ? instr.b : instr.a), name(swap ? instr.a : instr.b));
    }
    if (instr.b == kNoReg && instr.imm == 0) return line("test {0}, {0}", name(instr.a));
    line("cmp {}, {}", name(instr.a), second(instr));
  }

  void branchIf(Cond cond, const MInstr& instr, const std::string& target) override {
    Test test = testFor(cond);
    compare(instr, test.swap);
    if (cond == Cond::FEqual) {
      std::string unequal = newLabel();
      line("jp {}", unequal);
      line("je {}", target);
      return label(unequal);
    }
    if (cond == Cond::FNotEqual) {
      line("jp {}", target);
      return line("jne {}", target);
    }
    line("j{} {}", test.code, target);
  }

  void select(const MInstr& instr) {
    Reg def = instr.def, yes = instr.c, no = instr.d;
    if (isFloat(def)) {  // there is no conditional move for these
      std::string other = newLabel(), end = newLabel();
      branchIf(negate(instr.cond), instr, other);
      move(def, yes);
      if (def != no) line("jmp {}", end);
      label(other);
      move(def, no);
      return label(end);
    }
    Test test = testFor(instr.cond);
    compare(instr, test.swap);
    if (instr.cond == Cond::FEqual || instr.cond == Cond::FNotEqual) {
      // Unequal, or not comparable because one is a NaN.
      bool isEqual = instr.cond == Cond::FEqual;
      move(kHelper, isEqual ? yes : no);
      for (const char* code : {"ne", "p"}) {
        line("cmov{} {}, {}", code, name(kHelper), name(isEqual ? no : yes));
      }
      return move(def, kHelper);
    }
    if (def == yes) {
      return line("cmov{} {}, {}", testFor(negate(instr.cond)).code, name(def), name(no));
    }
    move(def, no);
    line("cmov{} {}, {}", test.code, name(def), name(yes));
  }

  void set(const MInstr& instr) {
    Test test = testFor(instr.cond);
    compare(instr, test.swap);
    line("set{} {}", instr.cond == Cond::FNotEqual ? "ne" : test.code, name8(instr.def));
    if (instr.cond == Cond::FEqual || instr.cond == Cond::FNotEqual) {
      bool equal = instr.cond == Cond::FEqual;
      line("set{} {}", equal ? "np" : "p", name8(kHelper));
      line("{} {}, {}", equal ? "and" : "or", name8(instr.def), name8(kHelper));
    }
    line("movzx {}, {}", name32(instr.def), name8(instr.def));
  }

  void allocate(const MInstr& instr, const std::string& empty) override {
    std::string run = std::format("qword ptr [rip + {}loonie_runs + ", target_.symbolPrefix());
    int64_t offset = layout::runOffset(instr.imm);
    line("mov rax, {}{}]", run, offset);
    line("lea {}, [rax + {}]", name(kHelper), layout::cellSize(instr.imm));
    line("cmp {}, {}{}]", name(kHelper), run, offset + layout::kWord);
    line("ja {}", empty);
    line("mov {}{}], {}", run, offset, name(kHelper));
    line("mov qword ptr [rax], {}", instr.constant);
  }

  void jumpTo(const std::string& label) override { line("jmp {}", label); }

  // --- Instructions ---

  void emit(const MInstr& instr) override {
    switch (instr.op) {
      case MOp::Move: return move(instr.def, instr.a);
      case MOp::MoveImm: return moveImmediate(instr.def, instr.imm);
      case MOp::Address: return line("lea {}, {}", name(instr.def), staticPlace(instr));
      case MOp::Add: return instr.isPair ? two("paddq", instr, true) : add(instr);
      case MOp::Sub: return two(instr.isPair ? "psubq" : "sub", instr, false);
      case MOp::Mul: return multiply(instr);
      case MOp::Div:
      case MOp::Mod: return divide(instr);
      case MOp::MulHigh: return line("imul {}", name(instr.b));  // rdx:rax = rax * b
      case MOp::And: return two(instr.isPair ? "pand" : "and", instr, true);
      case MOp::Or: return two(instr.isPair ? "por" : "or", instr, true);
      case MOp::Xor: return two(instr.isPair ? "pxor" : "xor", instr, true);
      case MOp::Shl: return shift("shl", instr);
      case MOp::Sar: return shift("sar", instr);
      case MOp::Shr: return shift("shr", instr);
      case MOp::Neg: move(instr.def, instr.a); return line("neg {}", name(instr.def));
      case MOp::Not: move(instr.def, instr.a); return line("xor {}, 1", name32(instr.def));
      case MOp::FAdd: return floats("add", instr, true);
      case MOp::FSub: return floats("sub", instr, false);
      case MOp::FMul: return floats("mul", instr, true);
      case MOp::FDiv: return floats("div", instr, false);
      case MOp::FNeg: return negateFloat(instr);
      case MOp::FSqrt:
        if (instr.isPair) return line("sqrtpd {}, {}", name(instr.def), name(instr.a));
        if (instr.def != instr.a) forgetOldValue(instr.def);
        return line("sqrtsd {}, {}", name(instr.def), name(instr.a));
      case MOp::Pair: return makePair(instr);
      case MOp::SecondHalf:
        move(instr.def, instr.a);
        return line("unpckhpd {0}, {0}", name(instr.def));
      case MOp::AddHalves: return addHalves(instr);
      case MOp::PairCompare: return comparePairs(instr);
      case MOp::PairMax:
      case MOp::PairMin: return bestOfPairs(instr);
      case MOp::LoadBytes: return loadPair(instr.def, place(instr, 1));
      case MOp::BytesOf: return spreadByte(instr);
      case MOp::BytesEq: return two("pcmpeqb", instr, true);
      case MOp::BytesLe: return bytesNotAbove(instr);
      case MOp::BytesAnd: return two("pand", instr, true);
      case MOp::BytesOr: return two("por", instr, true);
      case MOp::BytesNot: return flipBytes(instr);
      case MOp::BytesCount: return countBytes(instr);
      case MOp::IntToFloat:
        forgetOldValue(instr.def);
        return line("cvtsi2sd {}, {}", name(instr.def), name(instr.a));
      case MOp::FloatToInt: return line("cvttsd2si {}, {}", name(instr.def), name(instr.a));
      case MOp::FloatBits: return line("movq {}, {}", name(instr.def), name(instr.a));
      case MOp::Load:
        if (instr.isPair) return loadPair(instr.def, place(instr, 8));
        return load(instr.def, place(instr, 8));
      case MOp::LoadByte:
        return line("movzx {}, byte ptr {}", name32(instr.def), place(instr, 1));
      case MOp::StoreByte:
        if (instr.c != kNoReg) return line("mov {}, {}", place(instr, 1), name8(instr.c));
        return line("mov byte ptr {}, {}", place(instr, 1), instr.constant);
      case MOp::Store:
        if (instr.isPair) return storePair(place(instr, 8), instr.c);
        if (instr.c != kNoReg) return store(place(instr, 8), instr.c);
        return line("mov qword ptr {}, {}", place(instr, 8), instr.constant);
      case MOp::LoadStatic: return load(instr.def, staticPlace(instr));
      case MOp::StoreStatic: return store(staticPlace(instr), instr.a);
      case MOp::Set: return set(instr);
      case MOp::Select: return select(instr);
      case MOp::LoadSlot:
        if (instr.isPair) return loadPair(instr.def, onStack(slotOffset(instr.imm)));
        return load(instr.def, onStack(slotOffset(instr.imm)));
      case MOp::StoreSlot:
        if (instr.isPair) return storePair(onStack(slotOffset(instr.imm)), instr.a);
        return store(onStack(slotOffset(instr.imm)), instr.a);
      case MOp::StoreVariable:
        return store(onStack(slotOffset(function_.firstVariable + instr.imm)), instr.a);
      case MOp::LoadIncoming:
        return load(instr.def, std::format("[rbp + {}]", 16 + 8 * instr.imm));
      case MOp::StoreOutgoing: return store(onStack(8 * instr.imm), instr.a);
      case MOp::Call:
        if (instr.a != kNoReg) return line("call {}", name(instr.a));
        return line("call {}{}", target_.symbolPrefix(), instr.symbol);
      case MOp::Return: return epilogue();
      case MOp::Trap: return line("ud2");
      case MOp::MulAdd:
      case MOp::MulSub:
      case MOp::PairSelect:
      case MOp::Allocate:
      case MOp::Guard:
      case MOp::Jump:
      case MOp::Branch: return;  // not on this processor, or see Emitter
    }
  }

  void fail(const MInstr& guard) override {
    const runtime::FnInfo& fn = runtime::info(guard.fail);
    if (fn.params == "f") {
      move(kFirstFloat, guard.a);
    } else if (fn.params == "c") {
      immediate(rdi, guard.failArgument);
    } else if (fn.params == "i") {
      move(rdi, guard.a);
    } else if (fn.params == "ii") {
      // The second value could be in the register where the first one has to go.
      move(kHelper, guard.a);
      move(rsi, guard.b);
      move(rdi, kHelper);
    }
    line("call {}{}", target_.symbolPrefix(), fn.symbol);
  }
};

}  // namespace

const Target& x64(Target::System system) {
  static const Target macos = makeX64(Target::System::MacOS);
  static const Target linux_ = makeX64(Target::System::Linux);
  return system == Target::System::MacOS ? macos : linux_;
}

std::vector<ir::Line> emitX64(const MFunction& function, const Target& target) {
  std::vector<ir::Line> lines = X64Emitter(function, target).run();
  placeLoops(lines);
  return lines;
}

}  // namespace loonie::native
