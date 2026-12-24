// The intermediate representation of the native back end: functions made of basic
// blocks, blocks made of instructions, in SSA form (every value is defined once,
// and phis merge values where control flow meets).
#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "source.h"
#include "types.h"

namespace loonie::ir {

// The machine-level type of a value. The language type is gone by now, except
// where the garbage collector or the optimizer needs it (Instr::type).
enum class Ty : uint8_t { Void, I64, F64, Bool, Ref };

// What the optimizer may assume about an instruction.
enum Trait : unsigned {
  kPure = 1,         // depends only on its operands: may be moved, merged or dropped
  kGuard = 2,        // stops the program if a test fails, else returns its first operand
  kRead = 4,         // reads memory that a store or call may change
  kWrite = 8,        // changes memory
  kCall = 16,        // runs other code, which may collect garbage, print or stop the program
  kTerminator = 32,  // ends a block
};

// X(enumerator, name in dumps, traits)
//
// A guard returns the value it has checked, and whatever relies on the check uses
// that result. So the order "check, then use" is an ordinary data dependency, and
// no pass can break it by moving things around.
#define LOONIE_IR_OPS(X)                                                        \
  X(Param, "param", 0) /* imm: which one */                                     \
  X(Const, "const", kPure) /* imm: the 64 bits */                               \
  X(String, "string", kPure) /* imm: index in Module::strings */                \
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
  X(Neg, "neg", kPure)                                                          \
  X(FAdd, "fadd", kPure)                                                        \
  X(FSub, "fsub", kPure)                                                        \
  X(FMul, "fmul", kPure)                                                        \
  X(FDiv, "fdiv", kPure)                                                        \
  X(FNeg, "fneg", kPure)                                                        \
  X(FSqrt, "fsqrt", kPure)                                                      \
  X(Lt, "lt", kPure)                                                            \
  X(Le, "le", kPure)                                                            \
  X(Eq, "eq", kPure) /* also bools and references */                            \
  X(FLt, "flt", kPure)                                                          \
  X(FLe, "fle", kPure)                                                          \
  X(FEq, "feq", kPure)                                                          \
  X(Not, "not", kPure)                                                          \
  X(IntToFloat, "int_to_float", kPure)                                          \
  X(FloatToInt, "float_to_int", kPure) /* needs a float that fits */            \
  X(CheckNonZero, "check.nonzero", kGuard) /* int; stops with a division error */ \
  X(CheckFits, "check.fits", kGuard) /* float; stops if it is no 64-bit int */  \
  X(Call, "call", kCall) /* imm: index of the function in the module */         \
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
  Loc loc;
  int inlinedAt = -1;           // index into Function::inlineSites, or -1

  bool has(unsigned mask) const { return traits(op) & mask; }
  bool isConst() const { return op == Op::Const; }
};

struct Block {
  int id = 0;
  std::vector<Instr*> instrs;  // phis first, exactly one terminator last
  std::vector<Block*> preds;
  std::vector<Block*> succs;

  Instr* terminator() const { return instrs.back(); }
};

struct Local {
  std::string name;
  Ty ty;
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
  Loc loc;
  std::vector<Ty> params;
  Ty result = Ty::Void;
  std::vector<Local> locals;
  std::vector<InlineSite> inlineSites;
  std::vector<std::unique_ptr<Block>> blocks;  // the first one is the entry

  Block* entry() const { return blocks.front().get(); }
  Block* addBlock();
  Instr* create(Op op, Ty ty, std::vector<Instr*> args = {}, int64_t imm = 0, Loc loc = {});
  Instr* append(Block* block, Op op, Ty ty, std::vector<Instr*> args = {}, int64_t imm = 0,
                Loc loc = {});
  int instrCount() const { return static_cast<int>(pool_.size()); }

  // Drops blocks that the entry cannot reach, together with their phi operands,
  // and puts the rest in reverse postorder: every block comes before the blocks
  // it dominates.
  void removeUnreachable();

 private:
  std::vector<std::unique_ptr<Instr>> pool_;  // owns every instruction, used or not
  int nextBlock_ = 0;
};

struct Module {
  std::vector<std::unique_ptr<Function>> functions;
  std::vector<std::string> strings;  // the string constants
  int entry = 0;  // the function with the script's top-level statements

  Function* addFunction(std::string name);

  // Functions point back to their module, so it stays where it is.
  Module() = default;
  Module(const Module&) = delete;
  Module& operator=(const Module&) = delete;
};

void connect(Block* from, Block* to);

// --- Text form ---

// One line of a dump. The position lets a tool link it to the source.
struct Line {
  std::string text;
  Loc loc;
};
std::vector<Line> describe(const Function& function);
std::string dump(const Module& module);

// --- Verifier ---

// Checks the rules that every pass must keep: edges agree in both directions, phis
// match their predecessors, operands have the right types, and every definition
// dominates its uses. Returns the first problem, or "".
std::string verify(const Module& module);

}  // namespace loonie::ir
