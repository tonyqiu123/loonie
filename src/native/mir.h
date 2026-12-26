// The machine-level IR: what is left of a function after instruction selection.
// The operations are close to what both arm64 and x86-64 can do. The operands are
// registers: virtual ones (as many as needed) before register allocation, real ones
// after it.
#pragma once

#include <array>
#include <bit>
#include <cstdint>
#include <string>
#include <vector>

#include "ir/ir.h"
#include "runtime/abi.h"

namespace loonie::native {

// 0 to 31 are the general registers of the target, 32 to 63 the float registers,
// and everything from 64 on is virtual.
using Reg = int;
constexpr Reg kNoReg = -1;
constexpr Reg kFirstFloat = 32;
constexpr Reg kFirstVirtual = 64;
using RegMask = uint64_t;  // a set of real registers

constexpr RegMask maskOf(Reg reg) { return RegMask{1} << reg; }
constexpr bool isVirtual(Reg reg) { return reg >= kFirstVirtual; }

// Conditions of integer and float comparisons. The float ones are false when an
// operand is NaN, except for their Not... forms, which are the exact opposite.
enum class Cond : uint8_t {
  Equal, NotEqual, Less, LessEqual, Greater, GreaterEqual, Below, AboveEqual,
  FEqual, FNotEqual, FLess, FNotLess, FLessEqual, FNotLessEqual,
};
Cond negate(Cond cond);

enum class MOp : uint8_t {
  Move,         // def = a. Both general or both float
  MoveImm,      // def = imm. A float register gets the bits of a double
  Address,      // def = address of `symbol`
  Add, Sub, Mul, Div, Mod,        // def = a op (b or imm). See Target::wide
  MulHigh,                        // the upper half of the product, in the same way
  MulAdd, MulSub,                 // def = c + a * b, def = c - a * b. Only on arm64
  And, Or, Xor, Shl, Sar, Shr,
  Neg, Not,                       // Not is for bools: def = a ^ 1
  FAdd, FSub, FMul, FDiv, FNeg, FSqrt,  // of both halves if `isPair`
  // Add, Sub, And, Or and Xor are for two ints in such a register if `isPair`, without imm.
  Pair,         // def = the floats a and b in one register, or two ints
  // def = the second half of a, of ints only on arm64. The first one needs only a Move, or
  // FloatBits.
  SecondHalf,
  AddHalves,    // def = the first half of a + the second one
  // For both halves of pairs, floats or ints, as `cond` says. Ints only on arm64.
  PairCompare,  // def = all bits if `cond` holds for a and b, else 0
  PairMax,      // def = a if a > b, else b
  PairMin,      // def = a if a < b, else b
  PairSelect,   // def = b where the bits of a are set, else c. Only on arm64
  // Sixteen bytes in a register for pairs. The comparisons give 255 or 0 for each.
  LoadBytes,    // def = the bytes from a + b on. On x86-64, imm is added
  BytesOf,      // def = the lowest byte of a, sixteen times
  BytesEq, BytesLe, BytesAnd, BytesOr, BytesNot,
  BytesCount,   // def = how many bytes of a are 255. The others are 0
  IntToFloat, FloatToInt,
  FloatBits,    // def = the bits of the float a, or of the first half of a pair
  Load,         // def = the word at a + (b * 8 or imm)
  LoadByte,     // def = the byte at a + (b or imm)
  StoreByte,    // the byte at a + (b or imm) = c, or = constant if c is kNoReg
  Store,        // the word at a + (b * 8 or imm) = c, or = constant if c is kNoReg
  LoadStatic,   // def = the word at `symbol` + imm
  StoreStatic,  // the word at `symbol` + imm = a
  Set,          // def = 1 if `cond` holds for a and (b or imm), else 0
  Select,       // def = c if `cond` holds for a and (b or imm), else d
  LoadSlot,     // def = stack slot `imm`
  StoreSlot,    // stack slot `imm` = a
  StoreVariable,  // the slot of variable `imm` = a, see MFunction::firstVariable
  LoadIncoming,   // def = argument word `imm` that the caller left on the stack
  StoreOutgoing,  // argument word `imm` of the next call = a
  Call,         // call `symbol`, or the address in a. The arguments are in `uses`,
                // already in place
  Allocate,     // the result register = a new object of `imm` bytes with the header word
                // `constant`. Counts as a call, which it is if the free cells run out
  Guard,        // unless `cond` holds for a and (b or imm), call `fail`, which never returns
  Jump,         // to target
  Branch,       // to target if `cond` holds for a and (b or imm), else to otherwise
  Return,
  Trap,         // never reached
};

// Where an instruction comes from.
struct Position {
  Loc loc;
  int inlinedAt;  // index into ir::Function::inlineSites, or -1
};

struct MInstr {
  MOp op;
  Reg def = kNoReg;
  Reg a = kNoReg;
  Reg b = kNoReg;  // kNoReg means: use imm
  Reg c = kNoReg;  // stores, MulAdd, MulSub, Select and PairSelect only
  Reg d = kNoReg;  // Select only
  int64_t imm = 0;
  int64_t constant = 0;
  // b is first shifted to the left by `imm`. Only for Add, and on arm64 also for Sub, And, Or
  // and Xor.
  bool bIsShifted = false;
  // Works on two floats at a time: calculations, Load, Store, Move and the slots. The other
  // one is in the next word.
  bool isPair = false;
  // b is a single float for both halves of a. Only on arm64, and only for FMul.
  bool bIsSingle = false;
  // The value of a Select is c or d + 1. Only on arm64.
  bool takesNext = false;
  Cond cond = Cond::Equal;
  std::string symbol;
  runtime::Fn fail = {};
  int64_t failArgument = 0;  // for functions with a parameter "c"
  int target = -1;     // block numbers
  int otherwise = -1;

  // References that must stay alive up to here although this instruction does not
  // read them: arguments of a call that may collect garbage while it uses them, or
  // the array whose items are read through their address.
  std::vector<Reg> keepAlive;

  // Calls only.
  RegMask uses = 0;      // real registers that hold the arguments
  RegMask clobbers = 0;  // real registers that lose their value
  bool collects = false;  // needs a stack map

  bool divisorIsNotMinusOne = false;  // Div and Mod only

  int position = -1;     // index into MFunction::positions, for calls and guards
  int stackMap = -1;     // index into MFunction::stackMaps, set by the register allocator
  Position from = {kNoLoc, -1};  // for listings and debuggers
};

struct MPhi {
  Reg def;
  std::vector<Reg> args;  // one per predecessor
};

struct MBlock {
  std::vector<MPhi> phis;
  std::vector<MInstr> instrs;
  std::vector<int> preds, succs;
  int loopDepth = 0;
  bool isBeforeFrame = false;  // runs without the stack frame, see early_exit.h
};

struct MFunction {
  const ir::Function* source = nullptr;
  std::string symbol;
  std::vector<MBlock> blocks;  // in the order they are laid out
  std::vector<bool> isRef;     // by virtual register, counted from kFirstVirtual
  std::vector<bool> isFloat;
  std::vector<bool> isPair;    // of floats, or sixteen bytes. These have isFloat, too
  std::vector<Position> positions;

  // Set by the register allocator.
  int slotCount = 0;                         // 8 bytes each
  std::vector<std::vector<int>> stackMaps;   // the slots that hold live references
  RegMask savedRegisters = 0;                // callee-saved registers that are in use
  int outgoingWords = 0;                     // the most argument words that any call needs

  // By variable, if every one has a slot of its own for debuggers: whether it is a reference.
  std::vector<bool> variableIsRef;
  int firstVariable = 0;                     // its slot. The others follow

  Reg newRegister(bool asFloat, bool asRef = false, bool asPair = false) {
    isFloat.push_back(asFloat || asPair);
    isRef.push_back(asRef);
    isPair.push_back(asPair);
    return kFirstVirtual + static_cast<int>(isFloat.size()) - 1;
  }
  bool floatRegister(Reg reg) const {
    return isVirtual(reg) ? isFloat[reg - kFirstVirtual] : reg >= kFirstFloat;
  }
  bool holdsPair(Reg reg) const { return isVirtual(reg) && isPair[reg - kFirstVirtual]; }
};

// What the shared parts of the back end need to know about a processor.
struct Target {
  enum class Arch { Arm64, X64 };
  enum class System { MacOS, Linux };

  Arch arch;
  System system;
  // Registers that the allocator may hand out, best first. Those that a call destroys
  // come before those that a function has to save.
  std::vector<Reg> allocatable;
  std::vector<Reg> intArgs, floatArgs;
  Reg intResult, floatResult;
  Reg closure;  // how a closure is passed to its own code
  RegMask callerSaved;
  // Kept back for operands that are in stack slots and for breaking cycles of moves.
  std::array<Reg, 3> scratch;
  std::array<Reg, 3> floatScratch;  // the third is kNoReg if no instruction has three operands

  // Some processors want certain operands in certain registers. kNoReg: any will do.
  // Div and Mod take the dividend in `low` and leave the quotient there and the
  // remainder in `high`. MulHigh takes a factor in `low` and leaves its result in `high`.
  struct { Reg low = kNoReg, high = kNoReg; } wide;
  Reg shiftCount = kNoReg;
  // Instructions overwrite their first operand, so the two should share a register.
  bool resultIsFirstOperand = false;
  // One instruction can compare two ints with two others.
  bool comparesPairsOfInts = false;
  bool gainsFromEarlyWork = false;  // see opt/early_work.h

  // Can `imm` be the second operand of this instruction?
  bool fitsImmediate(MOp op, int64_t imm) const;
  // Can a store write this constant without a register?
  bool canStore(int64_t constant) const;
  // Does it take only one instruction to load this constant? For a float, `bits` are
  // those of the double.
  bool isCheap(int64_t bits, bool isFloat) const;
  // The same processor with only two registers of each kind that a call destroys and
  // two that it keeps.
  Target withFewRegisters() const;
  std::string symbolPrefix() const { return system == System::MacOS ? "_" : ""; }
};

bool isSmallFloat(double value);  // see Target::isCheap

const Target& arm64(Target::System system);
const Target& x64(Target::System system);

}  // namespace loonie::native
