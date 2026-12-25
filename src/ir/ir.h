// The intermediate representation of the native back end: functions made of basic
// blocks, blocks made of instructions, in SSA form (every value is defined once,
// and phis merge values where control flow meets).
#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "source.h"
#include "types.h"

namespace loonie::ir {

// The machine-level type of a value. The language type is gone by now, except
// where the garbage collector or the optimizer needs it (Instr::type).
// The last three are for calculating at once: two floats, two ints, and sixteen bytes.
enum class Ty : uint8_t { Void, I64, F64, Bool, Ref, F64x2, I64x2, Bytes };
constexpr bool isPair(Ty ty) { return ty == Ty::F64x2 || ty == Ty::I64x2; }
Ty lowered(const Type* type);

// What the optimizer may assume about an instruction.
enum Trait : unsigned {
  kPure = 1,         // depends only on its operands: may be moved, merged or dropped
  kGuard = 2,        // stops the program if a test fails, else returns its first operand
  kRead = 4,         // reads memory that a store or call may change
  kWrite = 8,        // changes memory
  kCall = 16,        // runs other code, which may collect garbage, print or stop the program
  kTerminator = 32,  // ends a block
  kAlloc = 64,       // makes an object: may collect garbage, and can be dropped if unused
};

// X(enumerator, name in dumps, traits)
//
// A guard returns the value it has checked, and whatever relies on the check uses
// that result. So the order "check, then use" is an ordinary data dependency, and
// no pass can break it by moving things around.
//
// The address of an array's items, or of the bytes of a string, is a plain number to
// the collector. So the ops that use it take the object as an operand too, which keeps
// it alive until then.
#define LOONIE_IR_OPS(X)                                                        \
  X(Param, "param", 0) /* imm: which one */                                     \
  X(Const, "const", kPure) /* imm: the 64 bits */                               \
  X(String, "string", kPure) /* imm: index in Module::strings */                \
  X(StaticClosure, "static_closure", kPure) /* imm: function index */           \
  X(Closure, "closure", 0) /* the closure that the function was called through */ \
  X(Phi, "phi", 0) /* one operand per predecessor, in the same order */         \
  /* Local variables, until the mem2reg pass turns them into SSA values */      \
  X(LocalGet, "local.get", 0) /* imm: which one */                              \
  X(LocalSet, "local.set", 0)                                                   \
  /* Ints wrap around. Div and Mod need a divisor that is not zero */           \
  X(Add, "add", kPure)                                                          \
  X(Sub, "sub", kPure)                                                          \
  X(Mul, "mul", kPure)                                                          \
  X(Div, "div", kPure)                                                          \
  X(Mod, "mod", kPure)                                                          \
  X(MulHigh, "mul_high", kPure) /* the upper 64 bits of the 128-bit product */   \
  X(Neg, "neg", kPure)                                                          \
  X(And, "and", kPure)                                                          \
  X(Or, "or", kPure)                                                            \
  X(Xor, "xor", kPure)                                                          \
  X(Shl, "shl", kPure) /* shifts use the low 6 bits of the count */             \
  X(Sar, "sar", kPure) /* keeps the sign */                                     \
  X(Shr, "shr", kPure) /* fills with zeros */                                   \
  /* Of two floats, or of two pairs (F64x2). Then each half is on its own */    \
  X(FAdd, "fadd", kPure)                                                        \
  X(FSub, "fsub", kPure)                                                        \
  X(FMul, "fmul", kPure)                                                        \
  X(FDiv, "fdiv", kPure)                                                        \
  X(FNeg, "fneg", kPure)                                                        \
  X(FSqrt, "fsqrt", kPure)                                                      \
  X(Pair, "pair", kPure) /* two floats in one register */                       \
  X(Half, "half", kPure) /* of a pair; imm: 0 or 1 */                           \
  X(AddHalves, "add_halves", kPure)                                             \
  /* Compares each half of two pairs. A half of the result has all bits set for yes, or */ \
  /* none. Only some processors can do that with ints, see opt::PassOptions */  \
  X(PairLt, "pair.lt", kPure)                                                   \
  X(PairLe, "pair.le", kPure)                                                   \
  X(PairEq, "pair.eq", kPure)                                                   \
  X(PairSelect, "pair.select", kPure) /* such a result; the pairs for yes and no */ \
  X(PairMax, "pair.max", kPure) /* a > b ? a : b in each half, so b if one is NaN */ \
  X(PairMin, "pair.min", kPure) /* a < b ? a : b */                             \
  /* Sixteen bytes at once. A comparison gives 255 for yes and 0 for no */      \
  X(BytesGet, "bytes.get", kRead) /* string or array, its data, first index */  \
  X(BytesOf, "bytes.of", kPure) /* int; its lowest byte sixteen times */        \
  X(BytesEq, "bytes.eq", kPure)                                                 \
  X(BytesLe, "bytes.le", kPure) /* without a sign */                            \
  X(BytesAnd, "bytes.and", kPure)                                               \
  X(BytesOr, "bytes.or", kPure)                                                 \
  X(BytesNot, "bytes.not", kPure)                                               \
  X(BytesCount, "bytes.count", kPure) /* how many are 255, if the others are 0 */ \
  X(Lt, "lt", kPure)                                                            \
  X(Le, "le", kPure)                                                            \
  X(Eq, "eq", kPure) /* also bools and references */                            \
  X(FLt, "flt", kPure)                                                          \
  X(FLe, "fle", kPure)                                                          \
  X(FEq, "feq", kPure)                                                          \
  X(Not, "not", kPure)                                                          \
  X(Select, "select", kPure) /* a bool; the result if it is true, and if not */ \
  X(IntToFloat, "int_to_float", kPure)                                          \
  X(FloatToInt, "float_to_int", kPure) /* needs a float that fits */            \
  X(CheckNonZero, "check.nonzero", kGuard) /* int; stops with a division error */ \
  X(CheckFits, "check.fits", kGuard) /* float; stops if it is no 64-bit int */  \
  X(CheckChar, "check.char", kGuard) /* int; stops if it is not in 0..255 */    \
  X(FloatBits, "float_bits", kPure) /* the 64 bits of a float, as an int */     \
  /* Objects. New ones get their contents as operands */                        \
  X(NewStruct, "new.struct", kAlloc) /* type; operands: the fields */           \
  X(NewArray, "new.array", kAlloc) /* type; operands: the items */              \
  X(NewClosure, "new.closure", kAlloc) /* imm: function; operands: captures */  \
  X(NewCell, "new.cell", kAlloc) /* operand: the first value */                 \
  /* A pair is this field and the next one */                                   \
  X(FieldGet, "field.get", kRead) /* type: the struct; imm: which field */      \
  X(FieldSet, "field.set", kWrite) /* struct, value */                          \
  /* An enum never changes, so nothing here counts as a read of memory. The last */ \
  /* two are right only behind a match that has found this variant */           \
  X(EmptyVariant, "empty_variant", kPure) /* its number; imm: index in the module */ \
  X(EnumNumber, "enum.number", kPure) /* which variant the object is */         \
  X(EnumGet, "enum.get", kPure) /* type: Variant::layout; imm: which field */   \
  X(Payload, "payload", kPure) /* of an enum that is null or else the payload */ \
  X(Capture, "capture", kPure) /* closure; imm: which captured value */         \
  X(CellGet, "cell.get", kRead)                                                 \
  X(CellSet, "cell.set", kWrite) /* cell, value */                              \
  /* Strings never change, so nothing here counts as a read of memory */        \
  X(StringLen, "string.len", kPure)                                             \
  X(StringData, "string.data", kPure) /* the address of the bytes */            \
  X(StringByte, "string.byte", kPure) /* string, its data, index */             \
  X(ByteString, "byte.string", kPure) /* the constant string of this one byte */ \
  /* A string while a loop builds it, see opt/strings.h. The capacity never changes */ \
  X(BufferData, "buffer.data", kPure) /* the address of the bytes */            \
  X(BufferCapacity, "buffer.capacity", kPure)                                   \
  X(StringPut, "string.put", kWrite) /* owner, its data, index, byte */         \
  X(ArrayLen, "array.len", kRead)                                               \
  X(ArrayCapacity, "array.capacity", kRead)                                     \
  X(ArrayData, "array.data", kRead) /* the address of the items */              \
  X(ArraySetLen, "array.set_len", kWrite) /* array, length */                   \
  X(CheckIndex, "check.index", kGuard) /* index, length; imm: 1 for a string */ \
  X(CheckNotEmpty, "check.not_empty", kGuard) /* the length of an array */      \
  X(ItemGet, "item.get", kRead) /* array, its data, index */                    \
  X(ItemSet, "item.set", kWrite) /* array, its data, index, value */            \
  /* Top-level variables that functions use. imm: which one */                  \
  X(CheckGlobal, "check.global", kGuard) /* stops if its let has not run */     \
  X(CheckGlobalSet, "check.global_set", kGuard) /* the same for assignments */  \
  X(GlobalGet, "global.get", kRead)                                             \
  X(GlobalSet, "global.set", kWrite)                                            \
  X(GlobalInit, "global.init", kWrite) /* the let statement itself */           \
  X(Call, "call", kCall) /* imm: index of the function in the module */         \
  X(CallClosure, "call.closure", kCall) /* closure, arguments */                \
  X(Runtime, "runtime", kCall) /* imm: which function of the runtime */         \
  X(Jump, "jump", kTerminator)                                                  \
  X(Branch, "branch", kTerminator) /* on a bool: first or second successor */   \
  X(Return, "return", kTerminator)                                              \
  X(Unreachable, "unreachable", kTerminator)

enum class Op : uint8_t {
#define X(name, text, traits) name,
  LOONIE_IR_OPS(X)
#undef X
};

std::string_view name(Op op);
unsigned traits(Op op);
std::string_view name(Ty ty);

struct Block;

struct Instr {
  Op op;
  Ty ty = Ty::Void;
  int id = 0;                   // its name in dumps: %id
  std::vector<Instr*> args;
  int64_t imm = 0;              // the meaning depends on the opcode, see the table
  const Type* type = nullptr;   // the language type, where the opcode needs one
  Block* block = nullptr;
  Loc loc = kNoLoc;
  int inlinedAt = -1;           // index into Function::inlineSites, or -1

  bool has(unsigned mask) const { return traits(op) & mask; }
  bool isConst() const { return op == Op::Const; }
};

struct Block {
  int id = 0;
  std::vector<Instr*> instrs;  // phis first, exactly one terminator last
  std::vector<Block*> preds;
  std::vector<Block*> succs;
  // Runs so seldom that calls in it are not worth inlining, and that its code can be out of
  // the way at the end of the function.
  bool isRare = false;

  Instr* terminator() const { return instrs.back(); }
};

struct Local {
  std::string name;
  Ty ty;
  // For debuggers, and only for variables of the program: null for those that the compiler
  // has added.
  const Type* type = nullptr;
  bool isInCell = false;  // the variable has the address of a cell with the value
  // It is visible to the code between these places. Parameters are visible everywhere.
  Loc from = kNoLoc;
  Loc to = kNoLoc;
};

// Remembers a call that the inliner has replaced by the body of the callee, so that
// stack traces can still show it.
struct InlineSite {
  int callee;  // Function::index
  Loc call;    // where the call was
  int parent;  // the inline site that the call itself was in, or -1
};

struct Module;

struct Function {
  const Module* module = nullptr;
  std::string name;
  std::shared_ptr<const Source> source;
  int index = 0;  // in Module::functions
  Loc loc = kNoLoc;  // where its name is. The script has none
  std::vector<Ty> params;
  Ty result = Ty::Void;
  // For functions that are called through a closure: which captured values are references.
  std::vector<bool> captureIsRef;
  bool isClosure = false;
  bool isUsed = true;  // false once all calls are gone. Then it needs no code
  std::vector<Local> locals;
  std::vector<InlineSite> inlineSites;
  std::vector<std::unique_ptr<Block>> blocks;  // the first one is the entry

  Block* entry() const { return blocks.front().get(); }
  Block* addBlock();
  Instr* create(Op op, Ty ty, std::vector<Instr*> args = {}, int64_t imm = 0, Loc loc = kNoLoc);
  Instr* append(Block* block, Op op, Ty ty, std::vector<Instr*> args = {}, int64_t imm = 0,
                Loc loc = kNoLoc);
  int instrCount() const { return static_cast<int>(pool_.size()); }

  // Drops blocks that the entry cannot reach, together with their phi operands,
  // and puts the rest in reverse postorder: every block comes before the blocks
  // it dominates.
  void removeUnreachable();

 private:
  std::vector<std::unique_ptr<Instr>> pool_;  // owns every instruction, used or not
  int nextBlock_ = 0;
};

// A top-level variable that functions use.
struct Global {
  std::string name;
  const Type* type;
};

struct Module {
  std::vector<std::unique_ptr<Function>> functions;
  std::vector<std::string> strings;   // the string constants
  std::vector<Global> globals;
  // Variants without a payload, of enums whose values are objects. One object is enough
  // for each. This is the number that it contains.
  std::vector<int> emptyVariants;
  std::vector<const Type*> types;     // those that values are created or printed with
  int entry = 0;  // the function with the script's top-level statements

  Function* addFunction(std::string name);
  int typeIndex(const Type* type);  // adds the type if it is new

  // Functions point back to their module, so it stays where it is.
  Module() = default;
  Module(const Module&) = delete;
  Module& operator=(const Module&) = delete;
};

// --- Editing the control flow ---

void connect(Block* from, Block* to);
// Removes one edge, and with it one operand of every phi in `to`.
void disconnect(Block* from, Block* to);
// Makes one edge from `from` to `to` go to `target` instead. `valueOf(phi)` is what
// the phis in `target` get for the new edge.
void redirect(Block* from, Block* to, Block* target,
              const std::function<Instr*(const Instr*)>& valueOf);
// Puts a new block on the edge from `from` to `to`, and returns it. It only jumps on.
Block* splitEdge(Function& function, Block* from, Block* to);
// Turns the branch at the end of `block` into a jump to one of its successors.
void branchToJump(Block* block, size_t taken);
// Takes instruction number `at` out of its block, and moves all that follow it to a new one,
// which it returns. The first block has no terminator then.
Block* splitAt(Function& function, Block* block, size_t at);

// --- Text form ---

// How much of its stack frame a function in assembly has made: nothing, saved the frame pointer
// of its caller, or set its own as well.
enum class Frame : uint8_t { None, Saved, Linked };

// One line of a dump. The position lets a tool link it to the source.
struct Line {
  std::string text;
  Loc loc = kNoLoc;
  int inlinedAt = -1;  // index into Function::inlineSites, or -1
  Frame frame = Frame::None;  // when this line starts
};
std::vector<Line> describe(const Function& function);
std::string dump(const Module& module);

// --- Verifier ---

// Checks the rules that every pass must keep: edges agree in both directions, phis
// match their predecessors, operands have the right types, and every definition
// dominates its uses. Returns the first problem, or "".
std::string verify(const Module& module);

}  // namespace loonie::ir
