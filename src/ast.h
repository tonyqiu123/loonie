// The syntax tree. Expressions and statements are closed sets, so each is a
// std::variant: a pass that forgets a node type does not compile, and a pass can
// replace a node in place (constant folding does).
#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <variant>
#include <vector>

#include "source.h"
#include "types.h"

namespace loonie {

struct Expr;
struct Stmt;
struct Function;
using ExprPtr = std::unique_ptr<Expr>;
using StmtPtr = std::unique_ptr<Stmt>;
using Block = std::vector<StmtPtr>;

enum class UnaryOp { Negate, Not };
enum class BinaryOp { Add, Sub, Mul, Div, Mod, Eq, Ne, Lt, Le, Gt, Ge, And, Or };
enum class Builtin { Print, Len, Push, Pop, Str, Int, Float, Sqrt, Clock };

std::string_view spelling(UnaryOp op);
std::string_view spelling(BinaryOp op);

struct IntLit { int64_t value; };
struct FloatLit { double value; };
struct BoolLit { bool value; };
struct StringLit { std::string value; };
struct NilLit {};

// A declared variable or function. The checker creates symbols and links every
// Name to one; later passes never look names up again.
struct Symbol {
  enum class Kind { Variable, LoopVariable, Function };

  std::string name;
  const Type* type = nullptr;
  Kind kind = Kind::Variable;
  int depth = 0;           // functions around the declaration; 0 is the script itself
  bool topLevel = false;   // declared in the outermost scope of the script
  bool captured = false;   // used by a function nested inside the declaring one
  bool assigned = false;   // assigned again after its declaration

  // Set by the optimizer when the variable always holds this literal.
  std::variant<std::monostate, IntLit, FloatLit, BoolLit, StringLit> constant;

  // Set by the compiler: where the value lives.
  bool global = false;
  int slot = -1;  // global index, function index (top-level fn), or register

  bool isTopLevelFunction() const { return kind == Kind::Function && topLevel; }
  // A variable that is both shared with a closure and changed later has to live
  // in a heap cell. Every other captured variable is simply copied.
  bool needsCell() const { return captured && assigned && !global; }
};

struct Name { std::string name; Symbol* symbol = nullptr; };
struct Unary { UnaryOp op; ExprPtr operand; };
struct Binary { BinaryOp op; ExprPtr left, right; };
struct Index { ExprPtr object, index; };
struct Field { ExprPtr object; std::string name; int slot = -1; };
struct ArrayLit { std::vector<ExprPtr> items; };
struct ArrayFill { ExprPtr value, count; };  // [value; count]
struct Lambda { std::unique_ptr<Function> function; };

struct Call {
  // What is being called. Decided by the checker.
  enum class Target { Value, TopLevelFunction, Builtin, Struct };

  ExprPtr callee;
  std::vector<ExprPtr> args;
  Target target = Target::Value;
  Builtin builtin = Builtin::Print;
};

using ExprNode = std::variant<IntLit, FloatLit, BoolLit, StringLit, NilLit, Name, Unary, Binary,
                              Call, Index, Field, ArrayLit, ArrayFill, Lambda>;

struct Expr {
  Loc loc;
  ExprNode node;
  const Type* type = nullptr;  // set by the checker
};

// A type as written in the source, before struct names are looked up.
struct TypeSyntax {
  enum class Kind { Named, Array, Function };
  Loc loc;
  Kind kind = Kind::Named;
  std::string name;                  // Named
  std::vector<TypeSyntax> args;      // Array: the element. Function: the parameters.
  std::vector<TypeSyntax> returns;   // Function: zero or one return type.
};

struct Param {
  Loc loc;
  std::string name;
  TypeSyntax type;
  Symbol* symbol = nullptr;
};

struct Function {
  Loc loc;
  std::string name;
  std::vector<Param> params;
  std::optional<TypeSyntax> returnType;  // empty means void
  Block body;
};

struct LetStmt {
  std::string name;
  std::optional<TypeSyntax> type;
  ExprPtr init;
  Symbol* symbol = nullptr;
};
// `target = value`, or `target op= value` when `compound` is set. The checker
// turns `x += e` on a variable into `x = x + e`, so later passes see `compound`
// only on an item or a field. It cannot be rewritten there, because the parts of
// the target are evaluated only once.
struct AssignStmt {
  struct Compound { BinaryOp op; Loc loc; };
  ExprPtr target, value;
  std::optional<Compound> compound;
};
struct ExprStmt { ExprPtr expr; };
struct IfStmt { ExprPtr condition; Block thenBlock, elseBlock; };
struct WhileStmt { ExprPtr condition; Block body; };
struct ForStmt { std::string name; ExprPtr from, to; Block body; Symbol* symbol = nullptr; };
struct ReturnStmt { ExprPtr value; };  // value may be null
struct BlockStmt { Block body; };
struct BreakStmt {};
struct ContinueStmt {};
struct FnStmt { std::unique_ptr<Function> function; Symbol* symbol = nullptr; };
struct StructStmt { std::string name; std::vector<Param> fields; };

using StmtNode = std::variant<LetStmt, AssignStmt, ExprStmt, IfStmt, WhileStmt, ForStmt,
                              ReturnStmt, BlockStmt, FnStmt, StructStmt, BreakStmt, ContinueStmt>;

struct Stmt {
  Loc loc;
  StmtNode node;
};

// One line of the printed tree. `type` is empty until the checker has run, and
// for nodes that have none.
struct TreeLine {
  int depth;
  std::string text;
  std::string type;
  Loc loc;
};

// The tree as lines, a node before its children.
std::vector<TreeLine> describeAst(const Block& program);
// The same as text, indented by depth.
std::string dumpAst(const Block& program);

}  // namespace loonie
