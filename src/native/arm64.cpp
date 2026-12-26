// The arm64 back end: registers, calling convention and instructions.
#include <algorithm>
#include <format>
#include <stdexcept>

#include "native/emit.h"
#include "native/emitter.h"
#include "native/layout.h"

namespace loonie::native {
namespace {

// x15, x16 and x17 are the scratch registers of the shared code. x14 belongs to this
// file. x18 is reserved by macOS. x29 and x30 are the frame pointer and return address.
constexpr Reg kHelper = 14;
constexpr Reg kFloatHelper = kFirstFloat + 31;
constexpr Reg kZero = 31;

Target makeArm64(Target::System system) {
  Target target{.arch = Target::Arch::Arm64, .system = system};
  for (Reg reg = 0; reg <= 13; ++reg) target.allocatable.push_back(reg);
  for (Reg reg = 19; reg <= 28; ++reg) target.allocatable.push_back(reg);
  // d8 to d15 are kept by callees, the others are not. d29 to d31 are scratch.
  for (Reg reg = 0; reg <= 7; ++reg) target.allocatable.push_back(kFirstFloat + reg);
  for (Reg reg = 16; reg <= 28; ++reg) target.allocatable.push_back(kFirstFloat + reg);
  for (Reg reg = 8; reg <= 15; ++reg) target.allocatable.push_back(kFirstFloat + reg);
  for (Reg reg = 0; reg <= 7; ++reg) {
    target.intArgs.push_back(reg);
    target.floatArgs.push_back(kFirstFloat + reg);
  }
  target.intResult = 0;
  target.floatResult = kFirstFloat;
  for (Reg reg : target.allocatable) {
    bool saved = (reg >= 19 && reg <= 28) || (reg >= kFirstFloat + 8 && reg <= kFirstFloat + 15);
    if (!saved) target.callerSaved |= maskOf(reg);
  }
  target.closure = 9;
  target.scratch = {16, 17, 15};
  target.floatScratch = {kFirstFloat + 30, kFirstFloat + 29, kFloatHelper};
  target.comparesPairsOfInts = true;
  target.gainsFromEarlyWork = true;
  return target;
}

std::string_view condition(Cond cond) {
  switch (cond) {
    case Cond::Equal:
    case Cond::FEqual: return "eq";
    case Cond::NotEqual:
    case Cond::FNotEqual: return "ne";
    case Cond::Less: return "lt";
    case Cond::LessEqual: return "le";
    case Cond::Greater: return "gt";
    case Cond::GreaterEqual: return "ge";
    case Cond::Below: return "lo";
    case Cond::AboveEqual: return "hs";
    // After fcmp with a NaN, N and Z are clear and C and V are set.
    case Cond::FLess: return "mi";
    case Cond::FNotLess: return "pl";
    case Cond::FLessEqual: return "ls";
    case Cond::FNotLessEqual: return "hi";
  }
  return "";
}

std::string name(Reg reg) {
  if (reg == kZero) return "xzr";
  return reg >= kFirstFloat ? std::format("d{}", reg - kFirstFloat) : std::format("x{}", reg);
}

// A register with two floats, as an operand of a calculation.
std::string pairName(Reg reg) { return std::format("v{}.2d", reg - kFirstFloat); }

class Arm64Emitter : public Emitter {
 public:
  using Emitter::Emitter;

 private:
  // --- Frame ---

  void linkFrame() override {
    line("stp x29, x30, [sp, #-16]!");
    frame_ = ir::Frame::Saved;
    line("mov x29, sp");
    frame_ = ir::Frame::Linked;
  }

  void prologue() override {
    linkFrame();
    // Touch every page on the way down, so that a large frame cannot jump over the
    // guard page at the end of the stack.
    int64_t left = frameBytes_;
    for (; left > 4096; left -= 4096) {
      line("sub sp, sp, #1, lsl #12");
      line("str xzr, [sp]");
    }
    if (left > 0) line("sub sp, sp, #{}", left);
    savedRegisters("str", "stp");
  }

  void epilogue() {
    if (frame_ != ir::Frame::None) {
      savedRegisters("ldr", "ldp");
      if (frameBytes_ > 0) line("mov sp, x29");
      line("ldp x29, x30, [sp], #16");
      frame_ = ir::Frame::None;
    }
    line("ret");
  }

  // Two at a time where possible.
  void savedRegisters(std::string_view single, std::string_view pair) {
    for (size_t i = 0; i < saved_.size(); ++i) {
      bool hasPartner = i + 1 < saved_.size() && savedOffset(i) <= 504 &&
                        (saved_[i] >= kFirstFloat) == (saved_[i + 1] >= kFirstFloat);
      if (!hasPartner) {
        memory(single, saved_[i], savedOffset(i));
        continue;
      }
      line("{} {}, {}, [sp, #{}]", pair, name(saved_[i]), name(saved_[i + 1]), savedOffset(i));
      ++i;
    }
  }

  // A load or store at sp + offset.
  void memory(std::string_view op, Reg reg, int64_t offset) {
    if (offset <= 32760) return line("{} {}, [sp, #{}]", op, name(reg), offset);
    immediate(kHelper, offset);
    line("{} {}, [sp, x{}]", op, name(reg), kHelper);
  }

  // The same for two floats, which can be anywhere.
  void pairMemory(std::string_view op, Reg reg, std::string base, int64_t offset) {
    bool isScaled = 0 <= offset && offset <= 65520 && offset % 16 == 0;
    if (!isScaled && (offset < -256 || offset > 255)) {
      immediate(kHelper, offset);
      line("add x{0}, {1}, x{0}", kHelper, base);
      base = name(kHelper);
      offset = 0;
      isScaled = true;
    }
    line("{}{} q{}, [{}, #{}]", op, isScaled ? "r" : "ur", reg - kFirstFloat, base, offset);
  }

  // --- Instructions ---

  void immediate(Reg reg, int64_t value) {
    // Build the value from 16-bit pieces, starting from all zeros or all ones,
    // whichever leaves less to do.
    auto bits = static_cast<uint64_t>(value);
    int zeros = 0, ones = 0;
    for (int shift = 0; shift < 64; shift += 16) {
      uint64_t piece = bits >> shift & 0xffff;
      zeros += piece == 0;
      ones += piece == 0xffff;
    }
    // The assembler picks the instruction if one is enough.
    if (std::max(zeros, ones) >= 3) return line("mov {}, #{}", name(reg), value);
    uint64_t filler = ones > zeros ? 0xffff : 0;
    bool first = true;
    for (int shift = 0; shift < 64; shift += 16) {
      uint64_t piece = bits >> shift & 0xffff;
      if (piece == filler) continue;
      if (first) {
        line("{} {}, #{}, lsl #{}", filler ? "movn" : "movz", name(reg),
             filler ? ~piece & 0xffff : piece, shift);
      } else {
        line("movk {}, #{}, lsl #{}", name(reg), piece, shift);
      }
      first = false;
    }
  }

  void moveImmediate(const MInstr& instr) {
    if (instr.def < kFirstFloat) return immediate(instr.def, instr.imm);
    if (instr.imm == 0) return line("fmov {}, xzr", name(instr.def));
    double value = std::bit_cast<double>(instr.imm);
    if (isSmallFloat(value)) return line("fmov {}, #{:.7f}", name(instr.def), value);
    immediate(kHelper, instr.imm);
    line("fmov {}, x{}", name(instr.def), kHelper);
  }

  // The second operand: a register or a number.
  std::string second(const MInstr& instr) const {
    if (instr.b == kNoReg) return std::format("#{}", instr.imm);
    return name(instr.b) + (instr.bIsShifted ? std::format(", lsl #{}", instr.imm) : "");
  }

  void three(std::string_view op, const MInstr& instr) {
    line("{} {}, {}, {}", op, name(instr.def), name(instr.a), second(instr));
  }
  void two(std::string_view op, const MInstr& instr) {
    line("{} {}, {}", op, name(instr.def), name(instr.a));
  }

  // Calculations with floats, or with two at a time.
  void floats(std::string_view op, const MInstr& instr) {
    auto text = [&](Reg reg) { return instr.isPair ? pairName(reg) : name(reg); };
    std::string rest = instr.b == kNoReg ? "" : ", " + text(instr.b);
    if (instr.bIsSingle) rest = std::format(", v{}.d[0]", instr.b - kFirstFloat);
    line("{} {}, {}{}", op, text(instr.def), text(instr.a), rest);
  }

  // Calculations with two ints at a time.
  void ints(std::string_view op, const MInstr& instr) {
    line("{} {}, {}, {}", op, pairName(instr.def), pairName(instr.a), pairName(instr.b));
  }

  void makePair(const MInstr& instr) {
    int to = instr.def - kFirstFloat;
    if (instr.a >= kFirstFloat) {
      return line("zip1 {}, {}, {}", pairName(instr.def), pairName(instr.a), pairName(instr.b));
    }
    line("dup v{}.2d, {}", to, name(instr.a));
    if (instr.b != instr.a) line("ins v{}.d[1], {}", to, name(instr.b));
  }

  void addHalves(const MInstr& instr) {
    if (instr.def >= kFirstFloat) return line("faddp {}, {}", name(instr.def), pairName(instr.a));
    line("addp {}, {}", name(kFloatHelper), pairName(instr.a));
    line("fmov {}, {}", name(instr.def), name(kFloatHelper));
  }

  // Sets all bits of each half where `cond` holds for a and b.
  void comparePairs(Cond cond, Reg def, Reg a, Reg b) {
    std::string_view op;
    switch (cond) {
      case Cond::Less: op = "cmgt"; break;  // b > a
      case Cond::LessEqual: op = "cmge"; break;
      case Cond::Equal: op = "cmeq"; break;
      case Cond::FLess: op = "fcmgt"; break;
      case Cond::FLessEqual: op = "fcmge"; break;
      case Cond::FEqual: op = "fcmeq"; break;
      default: throw std::logic_error("no comparison of pairs");
    }
    line("{} {}, {}, {}", op, pairName(def), pairName(b), pairName(a));
  }

  // def = yes where the bits of `mask` are set, else no. Each of the three instructions overwrites
  // another operand.
  void selectPairs(Reg def, Reg mask, Reg yes, Reg no) {
    if (def == no) return bytes("bit", def, yes, mask);
    if (def == yes) return bytes("bif", def, no, mask);
    if (def != mask) bytes("mov", def, mask);
    bytes("bsl", def, yes, no);
  }

  // Not fmaxnm, because that one never gives a NaN.
  void bestOfPairs(const MInstr& instr) {
    bool isMax = instr.op == MOp::PairMax;
    comparePairs(instr.cond, kFloatHelper, isMax ? instr.b : instr.a, isMax ? instr.a : instr.b);
    selectPairs(instr.def, kFloatHelper, instr.a, instr.b);
  }

  // Sixteen bytes at a time.
  void bytes(std::string_view op, Reg def, Reg a, Reg b = kNoReg) {
    auto text = [](Reg reg) { return std::format("v{}.16b", reg - kFirstFloat); };
    line("{} {}, {}{}", op, text(def), text(a), b == kNoReg ? "" : ", " + text(b));
  }

  void countBytes(const MInstr& instr) {
    // 255 is -1 with a sign, so the sum of all bytes is the number that is wanted, negated.
    line("addv b{}, v{}.16b", kFloatHelper - kFirstFloat, instr.a - kFirstFloat);
    line("smov {}, v{}.b[0]", name(instr.def), kFloatHelper - kFirstFloat);
    line("neg {0}, {0}", name(instr.def));
  }

  // Loads, stores and copies of two floats at a time.
  void movePair(const MInstr& instr) {
    switch (instr.op) {
      case MOp::Load: return pairMemory("ld", instr.def, name(instr.a), instr.imm);
      case MOp::Store: return pairMemory("st", instr.c, name(instr.a), instr.imm);
      case MOp::LoadSlot: return pairMemory("ld", instr.def, "sp", slotOffset(instr.imm));
      case MOp::StoreSlot: return pairMemory("st", instr.a, "sp", slotOffset(instr.imm));
      default: break;
    }
    line("mov v{}.16b, v{}.16b", instr.def - kFirstFloat, instr.a - kFirstFloat);
  }

  void compare(const MInstr& instr) {
    if (instr.a >= kFirstFloat) {
      line("fcmp {}, {}", name(instr.a), name(instr.b));
    } else if (instr.b == kNoReg && instr.imm < 0) {
      line("cmn {}, #{}", name(instr.a), -instr.imm);
    } else {
      line("cmp {}, {}", name(instr.a), second(instr));
    }
  }

  void allocate(const MInstr& instr, const std::string& empty) override {
    const auto& [run, end, next] = target_.scratch;
    address(name(run), std::format("loonie_runs+{}", layout::runOffset(instr.imm)));
    line("ldp {}, {}, [{}]", name(target_.intResult), name(end), name(run));
    line("add {}, {}, #{}", name(next), name(target_.intResult), layout::cellSize(instr.imm));
    line("cmp {}, {}", name(next), name(end));
    line("b.hi {}", empty);
    line("str {}, [{}]", name(next), name(run));
    immediate(next, instr.constant);
    line("str {}, [{}]", name(next), name(target_.intResult));
  }

  void jumpTo(const std::string& label) override { line("b {}", label); }

  void branchIf(Cond cond, const MInstr& instr, const std::string& label) override {
    bool zeroTest = instr.b == kNoReg && instr.imm == 0;
    if (zeroTest && (cond == Cond::Equal || cond == Cond::NotEqual)) {
      return line("{} {}, {}", cond == Cond::Equal ? "cbz" : "cbnz", name(instr.a), label);
    }
    compare(instr);
    line("b.{} {}", condition(cond), label);
  }

  // Two neighbouring stores of 16 bytes. On a Neoverse V3, the product of two matrices takes 18%
  // less time with one instruction for both. Loads can be joined as well, but short loops lose by
  // that and none gains.
  bool emitJoined(const MInstr& first, const MInstr& second) override {
    bool areStores = first.op == MOp::Store && second.op == MOp::Store;
    if (!areStores || !first.isPair || !second.isPair) return false;
    bool areNeighbours = first.a == second.a && first.imm + 16 == second.imm;
    bool fits = -1024 <= first.imm && first.imm <= 1008 && first.imm % 16 == 0;
    if (!areNeighbours || !fits) return false;
    line("stp q{}, q{}, [{}, #{}]", first.c - kFirstFloat, second.c - kFirstFloat, name(first.a),
         first.imm);
    return true;
  }

  void emit(const MInstr& instr) override {
    switch (instr.op) {
      case MOp::Move:
        if (instr.isPair) return movePair(instr);
        return two(instr.def >= kFirstFloat ? "fmov" : "mov", instr);
      case MOp::MoveImm: return moveImmediate(instr);
      case MOp::Address: return address(name(instr.def), instr.symbol);
      case MOp::Add:
      case MOp::Sub: {
        bool add = instr.op == MOp::Add;
        if (instr.isPair) return ints(add ? "add" : "sub", instr);
        if (instr.b != kNoReg || instr.imm >= 0) return three(add ? "add" : "sub", instr);
        return line("{} {}, {}, #{}", add ? "sub" : "add", name(instr.def), name(instr.a),
                    -instr.imm);
      }
      case MOp::Mul: return three("mul", instr);
      case MOp::MulHigh: return three("smulh", instr);
      case MOp::MulAdd:
      case MOp::MulSub:
        return line("{} {}, {}, {}, {}", instr.op == MOp::MulAdd ? "madd" : "msub", name(instr.def),
                    name(instr.a), name(instr.b), name(instr.c));
      // The instruction wraps for the smallest int divided by -1, as the language wants.
      case MOp::Div: return three("sdiv", instr);
      case MOp::Mod:
        line("sdiv x{}, {}, {}", kHelper, name(instr.a), name(instr.b));
        return line("msub {}, x{}, {}, {}", name(instr.def), kHelper, name(instr.b), name(instr.a));
      case MOp::And:
        if (instr.isPair) return bytes("and", instr.def, instr.a, instr.b);
        return three("and", instr);
      case MOp::Or:
        if (instr.isPair) return bytes("orr", instr.def, instr.a, instr.b);
        return three("orr", instr);
      case MOp::Xor:
        if (instr.isPair) return bytes("eor", instr.def, instr.a, instr.b);
        return three("eor", instr);
      case MOp::Shl: return three("lsl", instr);
      case MOp::Sar: return three("asr", instr);
      case MOp::Shr: return three("lsr", instr);
      case MOp::Neg: return two("neg", instr);
      case MOp::Not: return line("eor {}, {}, #1", name(instr.def), name(instr.a));
      case MOp::FAdd: return floats("fadd", instr);
      case MOp::FSub: return floats("fsub", instr);
      case MOp::FMul: return floats("fmul", instr);
      case MOp::FDiv: return floats("fdiv", instr);
      case MOp::FNeg: return floats("fneg", instr);
      case MOp::FSqrt: return floats("fsqrt", instr);
      case MOp::Pair: return makePair(instr);
      case MOp::SecondHalf:
        return line("mov {}, v{}.d[1]", name(instr.def), instr.a - kFirstFloat);
      case MOp::AddHalves: return addHalves(instr);
      case MOp::PairCompare: return comparePairs(instr.cond, instr.def, instr.a, instr.b);
      case MOp::PairMax:
      case MOp::PairMin: return bestOfPairs(instr);
      case MOp::PairSelect: return selectPairs(instr.def, instr.a, instr.b, instr.c);
      case MOp::LoadBytes:
        return line("ldr q{}, {}", instr.def - kFirstFloat, place(instr, 0));
      case MOp::BytesOf: return line("dup v{}.16b, w{}", instr.def - kFirstFloat, instr.a);
      case MOp::BytesEq: return bytes("cmeq", instr.def, instr.a, instr.b);
      case MOp::BytesLe: return bytes("cmhs", instr.def, instr.b, instr.a);  // b >= a
      case MOp::BytesAnd: return bytes("and", instr.def, instr.a, instr.b);
      case MOp::BytesOr: return bytes("orr", instr.def, instr.a, instr.b);
      case MOp::BytesNot: return bytes("mvn", instr.def, instr.a);
      case MOp::BytesCount: return countBytes(instr);
      case MOp::IntToFloat: return two("scvtf", instr);
      case MOp::FloatToInt: return two("fcvtzs", instr);
      case MOp::FloatBits: return two("fmov", instr);
      case MOp::Load:
        if (instr.isPair) return movePair(instr);
        return line("ldr {}, {}", name(instr.def), place(instr, 3));
      case MOp::LoadByte:
        return line("ldrb w{}, {}", instr.def, place(instr, 0));
      case MOp::StoreByte:
        return line("strb {}, {}", instr.c == kNoReg ? "wzr" : std::format("w{}", instr.c),
                    place(instr, 0));
      case MOp::Store:
        if (instr.isPair) return movePair(instr);
        return line("str {}, {}", name(instr.c == kNoReg ? kZero : instr.c), place(instr, 3));
      case MOp::LoadStatic: return staticMemory("ldr", instr.def, instr);
      case MOp::StoreStatic: return staticMemory("str", instr.a, instr);
      case MOp::Set:
        compare(instr);
        return line("cset {}, {}", name(instr.def), condition(instr.cond));
      case MOp::Select:
        compare(instr);
        return line("{} {}, {}, {}, {}",
                    instr.takesNext ? "csinc" : instr.def >= kFirstFloat ? "fcsel" : "csel",
                    name(instr.def), name(instr.c), name(instr.d), condition(instr.cond));
      case MOp::LoadSlot:
        if (instr.isPair) return movePair(instr);
        return memory("ldr", instr.def, slotOffset(instr.imm));
      case MOp::StoreSlot:
        if (instr.isPair) return movePair(instr);
        return memory("str", instr.a, slotOffset(instr.imm));
      case MOp::StoreVariable:
        return memory("str", instr.a, slotOffset(function_.firstVariable + instr.imm));
      case MOp::LoadIncoming:
        return line("ldr {}, [x29, #{}]", name(instr.def), 16 + 8 * instr.imm);
      case MOp::StoreOutgoing: return memory("str", instr.a, 8 * instr.imm);
      case MOp::Call:
        if (instr.a != kNoReg) return line("blr {}", name(instr.a));
        return line("bl {}{}", target_.symbolPrefix(), instr.symbol);
      case MOp::Return: return epilogue();
      case MOp::Trap: return line("brk #1");
      case MOp::Allocate:
      case MOp::Guard:
      case MOp::Jump:
      case MOp::Branch: return;  // see Emitter
    }
  }

  // The operand of a load or store, with the index in b shifted by `shift`. There is no room for a
  // constant next to an index.
  std::string place(const MInstr& instr, int shift) const {
    if (instr.b == kNoReg) return std::format("[{}, #{}]", name(instr.a), instr.imm);
    if (instr.imm != 0) throw std::logic_error("an address with a constant and an index");
    std::string scale = shift ? std::format(", lsl #{}", shift) : "";
    return std::format("[{}, {}{}]", name(instr.a), name(instr.b), scale);
  }

  void staticMemory(std::string_view op, Reg reg, const MInstr& instr) {
    bool macos = target_.system == Target::System::MacOS;
    std::string symbol = std::format("{}{}+{}", target_.symbolPrefix(), instr.symbol, instr.imm);
    line("adrp x{}, {}{}", kHelper, symbol, macos ? "@PAGE" : "");
    line("{} {}, [x{}, {}{}{}]", op, name(reg), kHelper, macos ? "" : ":lo12:", symbol,
         macos ? "@PAGEOFF" : "");
  }

  void address(const std::string& reg, const std::string& symbol) {
    if (target_.system == Target::System::MacOS) {
      line("adrp {}, _{}@PAGE", reg, symbol);
      line("add {}, {}, _{}@PAGEOFF", reg, reg, symbol);
    } else {
      line("adrp {}, {}", reg, symbol);
      line("add {}, {}, :lo12:{}", reg, reg, symbol);
    }
  }

  void fail(const MInstr& guard) override {
    const runtime::FnInfo& fn = runtime::info(guard.fail);
    if (fn.params == "f") {
      line("fmov d0, {}", name(guard.a));
    } else if (fn.params == "c") {
      immediate(0, guard.failArgument);
    } else if (fn.params == "i") {
      line("mov x0, {}", name(guard.a));
    } else if (fn.params == "ii") {
      // The second value could be in the register where the first one has to go.
      line("mov x{}, {}", kHelper, name(guard.a));
      line("mov x1, {}", name(guard.b));
      line("mov x0, x{}", kHelper);
    }
    line("bl {}{}", target_.symbolPrefix(), fn.symbol);
  }
};

}  // namespace

const Target& arm64(Target::System system) {
  static const Target macos = makeArm64(Target::System::MacOS);
  static const Target linux_ = makeArm64(Target::System::Linux);
  return system == Target::System::MacOS ? macos : linux_;
}

std::vector<ir::Line> emitArm64(const MFunction& function, const Target& target) {
  return Arm64Emitter(function, target).run();
}

}  // namespace loonie::native
