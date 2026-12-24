// The arm64 back end: registers, calling convention and instructions.
#include <algorithm>
#include <format>
#include <stdexcept>

#include "native/emit.h"

namespace loonie::native {
namespace {

// x15, x16 and x17 are the scratch registers of the shared code. x14 belongs to this
// file. x18 is reserved by macOS. x29 and x30 are the frame pointer and return address.
constexpr Reg kHelper = 14;
constexpr Reg kZero = 31;

Target makeArm64(Target::System system) {
  Target target{.arch = Target::Arch::Arm64, .system = system};
  for (Reg reg = 0; reg <= 13; ++reg) target.allocatable.push_back(reg);
  for (Reg reg = 19; reg <= 28; ++reg) target.allocatable.push_back(reg);
  // d8 to d15 are kept by callees, the others are not. d30 and d31 are scratch.
  for (Reg reg = 0; reg <= 7; ++reg) target.allocatable.push_back(kFirstFloat + reg);
  for (Reg reg = 16; reg <= 29; ++reg) target.allocatable.push_back(kFirstFloat + reg);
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
  target.floatScratch = {kFirstFloat + 30, kFirstFloat + 31};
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

class Emitter {
 public:
  Emitter(const MFunction& function, const Target& target)
      : function_(function), target_(target) {}

  std::vector<ir::Line> run() {
    layOutFrame();
    findJumpTargets();
    label(target_.symbolPrefix() + function_.symbol);
    prologue();
    for (size_t b = 0; b < function_.blocks.size(); ++b) {
      if (isSkipped(static_cast<int>(b))) continue;
      label(blockLabel(static_cast<int>(b)));
      next_ = static_cast<int>(b) + 1;
      while (next_ < static_cast<int>(function_.blocks.size()) && isSkipped(next_)) ++next_;
      for (const MInstr& instr : function_.blocks[b].instrs) {
        if (instr.position >= 0) loc_ = function_.positions[instr.position].loc;
        emit(instr);
        loc_ = {};
      }
    }
    for (const MInstr* guard : guards_) failure(*guard);
    return std::move(lines_);
  }

 private:
  template <typename... Args>
  void line(std::format_string<Args...> text, Args&&... args) {
    lines_.push_back({"  " + std::format(text, std::forward<Args>(args)...), loc_});
  }
  void label(const std::string& name) { lines_.push_back({name + ":", {}}); }

  std::string local(std::string_view kind, int number) const {
    return std::format("{}{}_{}_{}", target_.system == Target::System::MacOS ? "L" : ".L", kind,
                       function_.source->index, number);
  }
  std::string blockLabel(int block) const { return local("block", block); }

  // --- Frame ---

  // From high to low addresses:
  //
  //   arguments that did not fit in registers (in the caller's frame)
  //   return address, caller's frame pointer   <- x29
  //   saved registers
  //   stack slots
  //   arguments for calls                      <- sp
  void layOutFrame() {
    for (Reg reg : target_.allocatable) {
      if (function_.savedRegisters & maskOf(reg)) saved_.push_back(reg);
    }
    int words = function_.outgoingWords + function_.slotCount + static_cast<int>(saved_.size());
    frameBytes_ = (words * 8 + 15) & ~15;  // sp stays a multiple of 16
  }

  int64_t slotOffset(int64_t slot) const { return (function_.outgoingWords + slot) * 8; }
  int64_t savedOffset(size_t i) const { return slotOffset(function_.slotCount) + 8 * i; }

  void prologue() {
    line("stp x29, x30, [sp, #-16]!");
    line("mov x29, sp");
    // Touch every page on the way down, so that a large frame cannot jump over the
    // guard page at the end of the stack.
    int64_t left = frameBytes_;
    for (; left > 4096; left -= 4096) {
      line("sub sp, sp, #1, lsl #12");
      line("str xzr, [sp]");
    }
    if (left > 0) line("sub sp, sp, #{}", left);
    for (size_t i = 0; i < saved_.size(); ++i) memory("str", saved_[i], savedOffset(i));
  }

  void epilogue() {
    for (size_t i = 0; i < saved_.size(); ++i) memory("ldr", saved_[i], savedOffset(i));
    if (frameBytes_ > 0) line("mov sp, x29");
    line("ldp x29, x30, [sp], #16");
    line("ret");
  }

  // A load or store at sp + offset.
  void memory(std::string_view op, Reg reg, int64_t offset) {
    if (offset <= 32760) return line("{} {}, [sp, #{}]", op, name(reg), offset);
    immediate(kHelper, offset);
    line("{} {}, [sp, x{}]", op, name(reg), kHelper);
  }

  // --- Blocks ---

  bool isOnlyJump(int block) const {
    const auto& instrs = function_.blocks[block].instrs;
    return instrs.size() == 1 && instrs[0].op == MOp::Jump;
  }

  // Jumps to a block that only jumps on go straight to its target.
  void findJumpTargets() {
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

  bool isSkipped(int block) const { return block != 0 && finalTarget_[block] != block; }

  void jump(int block) {
    block = finalTarget_[block];
    if (block != next_) line("b {}", blockLabel(block));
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
    if (first) line("mov {}, #{}", name(reg), filler ? -1 : 0);
  }

  void moveImmediate(const MInstr& instr) {
    if (instr.def < kFirstFloat) return immediate(instr.def, instr.imm);
    if (instr.imm == 0) return line("fmov {}, xzr", name(instr.def));
    immediate(kHelper, instr.imm);
    line("fmov {}, x{}", name(instr.def), kHelper);
  }

  // The second operand: a register or a number.
  std::string second(const MInstr& instr) const {
    return instr.b == kNoReg ? std::format("#{}", instr.imm) : name(instr.b);
  }

  void three(std::string_view op, const MInstr& instr) {
    line("{} {}, {}, {}", op, name(instr.def), name(instr.a), second(instr));
  }
  void two(std::string_view op, const MInstr& instr) {
    line("{} {}, {}", op, name(instr.def), name(instr.a));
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

  // Compares and jumps if `cond` holds.
  void branchIf(Cond cond, const MInstr& instr, const std::string& target) {
    bool zeroTest = instr.b == kNoReg && instr.imm == 0;
    if (zeroTest && (cond == Cond::Equal || cond == Cond::NotEqual)) {
      return line("{} {}, {}", cond == Cond::Equal ? "cbz" : "cbnz", name(instr.a), target);
    }
    compare(instr);
    line("b.{} {}", condition(cond), target);
  }

  void emit(const MInstr& instr) {
    switch (instr.op) {
      case MOp::Move: return two(instr.def >= kFirstFloat ? "fmov" : "mov", instr);
      case MOp::MoveImm: return moveImmediate(instr);
      case MOp::Address: return address(name(instr.def), instr.symbol);
      case MOp::Add:
      case MOp::Sub: {
        bool add = instr.op == MOp::Add;
        if (instr.b != kNoReg || instr.imm >= 0) return three(add ? "add" : "sub", instr);
        return line("{} {}, {}, #{}", add ? "sub" : "add", name(instr.def), name(instr.a),
                    -instr.imm);
      }
      case MOp::Mul: return three("mul", instr);
      // The instruction wraps for the smallest int divided by -1, as the language wants.
      case MOp::Div: return three("sdiv", instr);
      case MOp::Mod:
        line("sdiv x{}, {}, {}", kHelper, name(instr.a), name(instr.b));
        return line("msub {}, x{}, {}, {}", name(instr.def), kHelper, name(instr.b), name(instr.a));
      case MOp::And: return three("and", instr);
      case MOp::Or: return three("orr", instr);
      case MOp::Xor: return three("eor", instr);
      case MOp::Shl: return three("lsl", instr);
      case MOp::Sar: return three("asr", instr);
      case MOp::Shr: return three("lsr", instr);
      case MOp::Neg: return two("neg", instr);
      case MOp::Not: return line("eor {}, {}, #1", name(instr.def), name(instr.a));
      case MOp::FAdd: return three("fadd", instr);
      case MOp::FSub: return three("fsub", instr);
      case MOp::FMul: return three("fmul", instr);
      case MOp::FDiv: return three("fdiv", instr);
      case MOp::FNeg: return two("fneg", instr);
      case MOp::FSqrt: return two("fsqrt", instr);
      case MOp::IntToFloat: return two("scvtf", instr);
      case MOp::FloatToInt: return two("fcvtzs", instr);
      case MOp::FloatBits: return two("fmov", instr);
      case MOp::Load: return line("ldr {}, {}", name(instr.def), place(instr));
      case MOp::LoadByte:
        return line("ldrb w{}, [{}, {}]", instr.def, name(instr.a), second(instr));
      case MOp::Store: return line("str {}, {}", name(instr.c), place(instr));
      case MOp::LoadStatic: return staticMemory("ldr", instr.def, instr);
      case MOp::StoreStatic: return staticMemory("str", instr.a, instr);
      case MOp::Set:
        compare(instr);
        return line("cset {}, {}", name(instr.def), condition(instr.cond));
      case MOp::LoadSlot: return memory("ldr", instr.def, slotOffset(instr.imm));
      case MOp::StoreSlot: return memory("str", instr.a, slotOffset(instr.imm));
      case MOp::LoadIncoming:
        return line("ldr {}, [x29, #{}]", name(instr.def), 16 + 8 * instr.imm);
      case MOp::StoreOutgoing: return memory("str", instr.a, 8 * instr.imm);
      case MOp::Call:
        if (instr.a != kNoReg) {
          line("blr {}", name(instr.a));
        } else {
          line("bl {}{}", target_.symbolPrefix(), instr.symbol);
        }
        return label(siteLabel(function_, instr.position, target_));
      case MOp::Guard:
        guards_.push_back(&instr);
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
      case MOp::Return: return epilogue();
      case MOp::Trap: return line("brk #1");
    }
  }

  std::string place(const MInstr& instr) const {
    if (instr.b == kNoReg) return std::format("[{}, #{}]", name(instr.a), instr.imm);
    return std::format("[{}, {}, lsl #3]", name(instr.a), name(instr.b));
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

  // The cold end of a guard, behind the function: report the error.
  void failure(const MInstr& guard) {
    loc_ = function_.positions[guard.position].loc;
    label(local("fail", guard.position));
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
    label(siteLabel(function_, guard.position, target_));
  }

  const MFunction& function_;
  const Target& target_;
  std::vector<ir::Line> lines_;
  Loc loc_;
  std::vector<Reg> saved_;
  int64_t frameBytes_ = 0;
  std::vector<int> finalTarget_;
  int next_ = 0;  // the block that comes right behind the current one
  std::vector<const MInstr*> guards_;
};

}  // namespace

const Target& arm64(Target::System system) {
  static const Target macos = makeArm64(Target::System::MacOS);
  static const Target linux_ = makeArm64(Target::System::Linux);
  return system == Target::System::MacOS ? macos : linux_;
}

std::vector<ir::Line> emitArm64(const MFunction& function, const Target& target) {
  return Emitter(function, target).run();
}

}  // namespace loonie::native
