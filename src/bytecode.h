// Bytecode: the instruction set, compiled functions, and the disassembler.
#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "heap.h"
#include "source.h"
#include "types.h"
#include "value.h"

namespace loonie {

// Every instruction is one 32-bit word: an 8-bit opcode and then either three
// 8-bit operands (a, b, c), one 8-bit and one 16-bit operand (a, bx), or one
// 24-bit jump distance. The string describes the operands in order:
//
//   w  register that is written           r  register that is read
//   u  small unsigned number              s  small signed number
//   t  type index (8 bits)                T  type index (16 bits)
//   K  constant index (16 bits)           I  signed integer (16 bits)
//   G  global index (16 bits)             F  function index (16 bits)
//   L  jump distance (16 bits)            J  jump distance (24 bits)
//   l  library function (8 bits)
//
// The disassembler and the peephole pass both read these strings.
#define LOONIE_OPCODES(X)                                                      \
  /* Moving values */                                                          \
  X(LOAD_CONST, "wK")                                                          \
  X(LOAD_INT, "wI") /* also bools */                                           \
  X(MOVE, "wr")                                                                \
  X(GET_GLOBAL, "wG")                                                          \
  X(SET_GLOBAL, "rG")                                                          \
  X(INIT_GLOBAL, "rG") /* the first store, by the let statement */             \
  X(GET_CAPTURE, "wu")                                                         \
  X(NEW_CELL, "wru") /* c: the content is a reference */                       \
  X(GET_CELL, "wr")                                                            \
  X(SET_CELL, "rr") /* a: the cell, b: the new content */                      \
  /* Arithmetic and comparison. _I is int, _F float, _S string */              \
  X(ADD_I, "wrr")                                                              \
  X(ADD_INT, "wrs") /* int plus a small constant, made by the peephole pass */ \
  X(SUB_I, "wrr")                                                              \
  X(MUL_I, "wrr")                                                              \
  X(DIV_I, "wrr")                                                              \
  X(MOD_I, "wrr")                                                              \
  X(NEG_I, "wr")                                                               \
  X(AND_I, "wrr")                                                              \
  X(OR_I, "wrr")                                                               \
  X(XOR_I, "wrr")                                                              \
  X(SHL_I, "wrr")                                                              \
  X(SHR_I, "wrr") /* keeps the sign */                                         \
  X(USHR_I, "wrr") /* fills with zeros */                                      \
  X(ADD_F, "wrr")                                                              \
  X(SUB_F, "wrr")                                                              \
  X(MUL_F, "wrr")                                                              \
  X(DIV_F, "wrr")                                                              \
  X(NEG_F, "wr")                                                               \
  X(LT_I, "wrr")                                                               \
  X(LE_I, "wrr")                                                               \
  X(EQ_I, "wrr") /* same 64 bits: ints, bools, chars, struct references */     \
  X(LT_F, "wrr")                                                               \
  X(LE_F, "wrr")                                                               \
  X(EQ_F, "wrr")                                                               \
  X(EQ_S, "wrr")                                                               \
  X(NOT, "wr")                                                                 \
  X(INT_TO_FLOAT, "wr")                                                        \
  X(FLOAT_TO_INT, "wr")                                                        \
  X(INT_TO_CHAR, "wr")                                                         \
  X(SQRT, "wr")                                                                \
  /* Control flow. Distances count from the next instruction */                \
  X(JUMP, "J")                                                                 \
  X(JUMP_IF_FALSE, "rL")                                                       \
  X(JUMP_IF_TRUE, "rL")                                                        \
  X(SWITCH, "ru") /* b JUMP words follow; run number a of them */              \
  /* Compare a and b. If the answer equals c, run the JUMP in the next word; */\
  /* if not, skip it. Made by the peephole pass */                             \
  X(JUMP_LT_I, "rru")                                                          \
  X(JUMP_LE_I, "rru")                                                          \
  X(JUMP_EQ_I, "rru")                                                          \
  X(JUMP_LT_F, "rru")                                                          \
  X(JUMP_LE_F, "rru")                                                          \
  X(FOR_LOOP, "rr") /* add 1 to a; if a < b run the JUMP in the next word */   \
  X(CALL, "wr") /* call the closure in b; the arguments follow in ARGS words */\
  X(CALL_FN, "wF") /* call a top-level function without a closure */           \
  X(CALL_LIBRARY, "wlu") /* call b with c arguments, in ARGS words as well */ \
  X(ARGS, "rrr") /* up to three argument registers of the call before it */    \
  X(RETURN, "r")                                                               \
  X(RETURN_VOID, "")                                                           \
  X(CLOSURE, "wF")                                                             \
  /* Arrays, strings and structs */                                            \
  X(NEW_ARRAY, "wu") /* b: the ItemKind */                                     \
  X(FILL, "rrr") /* append c copies of b to a */                               \
  X(PUSH, "rr")                                                                \
  X(POP, "wr")                                                                 \
  X(LEN_ARRAY, "wr")                                                           \
  X(LEN_STRING, "wr")                                                          \
  X(GET_INDEX, "wrr")                                                          \
  X(SET_INDEX, "rrr")                                                          \
  X(GET_INDEX_BYTE, "wrr") /* for [bool] and [char] */                         \
  X(SET_INDEX_BYTE, "rrr")                                                     \
  X(CHAR_AT, "wrr")                                                            \
  X(SLICE_ARRAY, "wrr") /* b[c..d], where d is in the ARGS word that follows */\
  X(SLICE_STRING, "wrr")                                                       \
  X(CONCAT, "wrr")                                                             \
  X(TO_STRING, "wrt")                                                          \
  X(CHAR_TO_STRING, "wr")                                                      \
  X(NEW_STRUCT, "wT") /* the field values follow in ARGS words */              \
  X(GET_FIELD, "wru")                                                          \
  X(SET_FIELD, "rur") /* a.field[b] = c */                                     \
  /* Everything else */                                                        \
  X(PRINT, "rtu") /* c: the character to print after the value */              \
  X(CLOCK, "w")

enum class Op : uint8_t {
#define X(name, operands) name,
  LOONIE_OPCODES(X)
#undef X
};

std::string_view opName(Op op);
std::string_view opOperands(Op op);

using Reg = uint8_t;
constexpr Reg kNoReg = 255;  // fills the unused places of an ARGS word

class Instr {
 public:
  static Instr abc(Op op, int a = 0, int b = 0, int c = 0) {
    return Instr(static_cast<uint32_t>(op) | (a & 0xff) << 8 | (b & 0xff) << 16 |
                 static_cast<uint32_t>(c & 0xff) << 24);
  }
  static Instr abx(Op op, int a, int bx) { return abc(op, a, bx, bx >> 8); }
  static Instr jump(int distance) {
    return abc(Op::JUMP, distance, distance >> 8, distance >> 16);
  }

  Op op() const { return static_cast<Op>(word_ & 0xff); }
  Reg a() const { return (word_ >> 8) & 0xff; }
  Reg b() const { return (word_ >> 16) & 0xff; }
  Reg c() const { return word_ >> 24; }
  int sc() const { return static_cast<int8_t>(c()); }
  int bx() const { return word_ >> 16; }
  int sbx() const { return static_cast<int16_t>(bx()); }

  // Jumps: JUMP has a 24-bit distance, the conditional ones have 16 bits.
  bool isJump() const {
    return op() == Op::JUMP || op() == Op::JUMP_IF_FALSE || op() == Op::JUMP_IF_TRUE;
  }
  int distance() const {
    return op() == Op::JUMP ? static_cast<int32_t>(word_) >> 8 : sbx();
  }
  Instr withDistance(int distance) const {
    return op() == Op::JUMP ? jump(distance) : abx(op(), a(), distance);
  }

 private:
  explicit Instr(uint32_t word) : word_(word) {}
  uint32_t word_;
};
static_assert(sizeof(Instr) == 4);

// How a new closure gets one captured value.
struct Capture {
  bool fromRegister;  // a register of the enclosing function, or one of its own captures
  uint8_t index;
};

// One compiled function.
struct Proto {
  std::string name;
  int paramCount = 0;
  int registerCount = 0;
  std::vector<Instr> code;
  std::vector<Loc> locs;  // locs[i] is the source position of code[i]
  std::vector<Value> constants;
  std::vector<const Type*> constantTypes;  // for the disassembler
  std::vector<Capture> captures;
  std::vector<uint8_t> captureIsRef;
  ClosureShape closureShape;  // the same for the collector, set when the function is complete

  // Which registers hold references. A register keeps one kind for the whole
  // function, so one list per function is enough for the garbage collector.
  std::vector<Reg> refRegisters;
  // refRegisters without the parameters. Set to null on entry, so the collector
  // never sees a leftover from an earlier call.
  std::vector<Reg> clearOnEntry;
  // Registers that only ever hold unnamed intermediate results. The instruction
  // that uses such a result is its last reader. The peephole pass relies on it.
  std::vector<bool> isTemporary;

  // For a function that is complete except for refRegisters and what follows from them.
  void setReferences(std::vector<Reg> registers);
};

struct GlobalInfo {
  std::string name;
  bool isRef;
};

// Everything the VM needs. A REPL keeps adding to one Program.
struct Program {
  Sources sources;
  std::vector<std::unique_ptr<Proto>> functions;
  std::vector<GlobalInfo> globals;
  std::vector<const Type*> types;  // structs to create and types to print
  // String constants belong to the program and are never collected. The objects
  // point to the texts; a deque never moves its items.
  std::deque<std::string> texts;
  std::deque<StringObject> strings;
  // The variants without a payload that are objects, for the same reason. The field with
  // the number of the variant sits right behind the object, as in any struct.
  struct EmptyVariant {
    StructObject object;
    Value number;
  };
  std::deque<EmptyVariant> emptyVariants;

  Value addString(std::string text);
  Value addEmptyVariant(const Type* layout, int number);
};
static_assert(sizeof(Program::EmptyVariant) == sizeof(StructObject) + sizeof(Value));

// One instruction as text. The note names what an index stands for: a constant,
// a global, a type or a function.
struct InstrText {
  std::string_view name;
  std::string operands;
  std::string note;
};

InstrText describe(const Proto& proto, size_t index, const Program& program);
std::string disassemble(const Proto& proto, const Program& program);

}  // namespace loonie
