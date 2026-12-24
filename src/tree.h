// The typed tree: the program after the checker. Every name is linked to its
// Symbol, every expression has a type, and shorthand such as `x += 1` is spelled
// out. The optimizer changes it in place, and both back ends read it. What they may
// rely on is in docs/internals/ir-contract.md.
//
// Expressions and statements are closed sets, so each is a std::variant: a pass
// that forgets a node type does not compile, and a pass can replace a node in place
// (constant folding does).
#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <variant>
#include <vector>

#include "operators.h"
#include "source.h"
#include "types.h"

namespace loonie {

struct Expr;
struct Stmt;
struct Function;
using ExprPtr = std::unique_ptr<Expr>;
using StmtPtr = std::unique_ptr<Stmt>;
using Block = std::vector<StmtPtr>;

#define LOONIE_BUILTINS(X) \
  X(Print, "print")        \
  X(Len, "len")            \
  X(Push, "push")          \
  X(Pop, "pop")            \
  X(Str, "str")            \
  X(Int, "int")            \
  X(Float, "float")        \
  X(Char, "char")          \
  X(Slice, "slice")        \
  X(Sqrt, "sqrt")          \
  X(Clock, "clock")

// Slice is what `a[from..to]` becomes. `to` is left out for `a[from..]`. Programs
// cannot call it by name.
enum class Builtin {
#define X(name, text) name,
  LOONIE_BUILTINS(X)
#undef X
};

std::string_view spelling(Builtin builtin);

struct IntLit { int64_t value; };  // also a char, see Expr::type
struct FloatLit { double value; };
struct BoolLit { bool value; };
struct StringLit { std::string value; };
struct EnumLit { int variant; std::vector<ExprPtr> args; };

// A declared variable or function. The checker owns the symbols and links every
// Name to one; later passes never look names up again.
struct Symbol {
  enum class Kind { Variable, LoopVariable, Constant, Function, Generic, Library };

  std::string name;
  const Type* type = nullptr;
  Kind kind = Kind::Variable;
  Loc loc;                 // of the name where it is declared
  int depth = 0;           // functions around the declaration; 0 is the script itself
  bool topLevel = false;   // declared in the outermost scope of the script
  bool captured = false;   // used by a function nested inside the declaring one
  bool assigned = false;   // assigned again after it got its first value

  // The value of a `const`, set by the checker, which also puts it in place of every
  // use. The optimizer sets it for a variable that always holds this literal.
  std::variant<std::monostate, IntLit, FloatLit, BoolLit, StringLit> constant;
  int library = -1;  // for Kind::Library, the place in libraryFunctions()

  // Set by the compiler: where the value lives.
  bool global = false;
  int slot = -1;  // global index, function index (top-level fn), or register

  bool isTopLevelFunction() const { return kind == Kind::Function && topLevel; }
  // A variable that is both shared with a closure and changed later has to live
  // in a heap cell. Every other captured variable is simply copied.
  bool needsCell() const { return captured && assigned && !global; }
};

struct Name { Symbol* symbol; };
struct Unary { UnaryOp op; ExprPtr operand; };
struct Binary { BinaryOp op; ExprPtr left, right; };
struct Index { ExprPtr object, index; };
struct Field { ExprPtr object; std::string name; int slot; };
struct ArrayLit { std::vector<ExprPtr> items; };
struct ArrayFill { ExprPtr value, count; };  // [value; count]
struct Lambda { std::unique_ptr<Function> function; };
// Runs the statements and then gives the value, which is null if the type is void. The
// statements can also leave with return, break or continue.
struct BlockExpr { Block stmts; ExprPtr value; };

struct Call {
  // Value calls a closure. TopLevelFunction needs none, and its callee is a Name.
  // Struct makes an instance of the expression's type; the arguments are the fields.
  // Library is a function in libraryFunctions().
  enum class Target { Value, TopLevelFunction, Builtin, Struct, Library };

  Target target;
  ExprPtr callee;  // null for the last three
  std::vector<ExprPtr> args;
  Builtin builtin = Builtin::Print;
  int library = -1;
};

using ExprNode = std::variant<IntLit, FloatLit, BoolLit, StringLit, EnumLit, Name, Unary,
                              Binary, Call, Index, Field, ArrayLit, ArrayFill, Lambda, BlockExpr>;

struct Expr {
  Loc loc;      // where errors point
  Range range;  // the text it comes from
  const Type* type;
  ExprNode node;
};

struct Function {
  Loc loc;
  std::string name;
  std::vector<Symbol*> params;
  const Type* type;  // Kind::Function
  Block body;
};

// Without an `init`, the variable is assigned before anyone reads it.
struct LetStmt { ExprPtr init; Symbol* symbol; };
// `target = value`, or `target op= value` when `compound` is set. That is the case
// only for an item or a field, because the parts of the target are evaluated only
// once. On a variable, `x += e` arrives as `x = x + e`.
struct AssignStmt {
  struct Compound { BinaryOp op; Loc loc; };
  ExprPtr target, value;
  std::optional<Compound> compound;
};
struct ExprStmt { ExprPtr expr; };
struct IfStmt { ExprPtr condition; Block thenBlock, elseBlock; };
// Runs the arm that lists the variant of the subject, or else `otherwise`. All patterns
// come down to this and to IfStmt: see src/check/lower_match.h.
struct MatchStmt {
  struct Arm {
    std::vector<int> variants;
    std::vector<Symbol*> payload;  // for a single variant; null where nobody uses the value
    Block body;
  };
  ExprPtr subject;
  std::vector<Arm> arms;
  Block otherwise;
};
struct WhileStmt { ExprPtr condition; Block body; };
struct ForStmt { ExprPtr from, to; Block body; Symbol* symbol; };
struct ReturnStmt { ExprPtr value; };  // value may be null
// A LeaveStmt can only jump behind a block with an exit. `levels` says how many of those to
// pass on the way out: 0 is the nearest one around it.
struct BlockStmt { Block body; bool hasExit = false; };
struct LeaveStmt { int levels; };
struct BreakStmt {};
struct ContinueStmt {};
struct FnStmt { std::unique_ptr<Function> function; Symbol* symbol; };

using StmtNode = std::variant<LetStmt, AssignStmt, ExprStmt, IfStmt, MatchStmt, WhileStmt, ForStmt,
                              ReturnStmt, BlockStmt, LeaveStmt, BreakStmt, ContinueStmt, FnStmt>;

struct Stmt {
  Loc loc;  // the declared name if there is one, or else the first token
  Range range;
  StmtNode node;
};

// One line of the printed tree. `type` is empty for nodes that have none.
struct TreeLine {
  int depth;
  std::string text;
  std::string type;
  Loc loc;
};

// The tree as lines, a node before its children.
std::vector<TreeLine> describeTree(const Block& program);
// The same as text, indented by depth.
std::string dumpTree(const Block& program);

}  // namespace loonie
