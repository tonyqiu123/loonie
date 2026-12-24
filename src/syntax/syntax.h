// The syntax tree: the program as it was written, before anyone knows what the
// names mean. The parser builds it and nothing changes it afterwards. The checker
// reads it and builds the typed tree (tree.h).
#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "operators.h"
#include "source.h"

namespace loonie::syntax {

struct Expr;
struct Stmt;
struct Function;
struct Type;
struct Arm;
struct Pattern;
using ExprPtr = std::unique_ptr<Expr>;
using StmtPtr = std::unique_ptr<Stmt>;
using Block = std::vector<StmtPtr>;

// A name where it is declared, or the name of a field.
struct Ident {
  Loc loc;
  std::string text;
};

// The name of something at the top level of a file: Point, or geometry.Point if it comes
// from a file that `import geometry;` has brought in.
struct Path {
  Loc loc;  // of the name
  std::string module;  // or ""
  std::string text;
  Loc moduleLoc = kNoLoc;
};

// The T: Ordered + Printable in fn largest<T: Ordered + Printable>(...)
struct TypeParam {
  Loc loc;
  std::string text;
  std::vector<Path> bounds;  // names of interfaces
};

// Whether a name is one of a variant, a struct or a constant when it stands in a pattern.
inline bool startsWithCapital(std::string_view name) { return name[0] >= 'A' && name[0] <= 'Z'; }

struct IntLit { int64_t value; };
struct FloatLit { double value; };
struct BoolLit { bool value; };
struct CharLit { unsigned char value; };
struct StringLit { std::string value; };
// f"a {x} b": the texts before, between and after the values, one more than there
// are values.
struct Interpolation { std::vector<std::string> texts; std::vector<ExprPtr> values; };
struct Name {
  std::string name;
  std::vector<Type> typeArgs;
  std::string module;  // see Path
  Loc moduleLoc = kNoLoc;
};
struct Unary { UnaryOp op; ExprPtr operand; };
struct Binary { BinaryOp op; ExprPtr left, right; };
struct Call { ExprPtr callee; std::vector<ExprPtr> args; };
struct Index { ExprPtr object, index; };
struct Slice { ExprPtr object, from, to; };  // object[from..to]; both may be null
struct Field { ExprPtr object; Ident name; };
struct ArrayLit { std::vector<ExprPtr> items; };
struct TupleLit { std::vector<ExprPtr> items; };  // (a, b), at least two
struct ArrayFill { ExprPtr value, count; };  // [value; count]
struct Lambda { std::unique_ptr<Function> function; };
// { stmts value }. There is a value if the block ends with an expression without a ';'.
struct ValueBlock { Block stmts; ExprPtr value; };
// if condition { ... } else { ... }, or `if let pattern = condition`. The pattern can be null.
struct If {
  std::unique_ptr<Pattern> pattern;
  ExprPtr condition;
  ValueBlock thenBlock;
  std::optional<ValueBlock> elseBlock;
};
struct Match { ExprPtr subject; std::vector<Arm> arms; };
struct Try { ExprPtr operand; };  // operand?

using ExprNode = std::variant<IntLit, FloatLit, BoolLit, CharLit, StringLit, Interpolation,
                              Name, Unary, Binary, Call, Index, Slice, Field, ArrayLit, TupleLit,
                              ArrayFill, Lambda, If, Match, Try>;

struct Expr {
  Loc loc;      // where errors point: the operator of a + b, the name in f(x)
  Range range;  // all of it
  ExprNode node;
};

// A type as written, before struct names are looked up.
struct Type {
  enum class Kind { Named, Array, Tuple, Function };
  Loc loc;
  Kind kind = Kind::Named;
  std::string name;           // Named, and see Path for the module
  std::string module;
  Loc moduleLoc = kNoLoc;
  // Named: what is between < and >. Array: the element. Tuple: the items. Function: the
  // parameters.
  std::vector<Type> args;
  std::vector<Type> returns;  // Function: zero or one return type.
};

// What a value is compared with in a match. A name that starts with a capital letter is
// a variant, a struct or a constant. Any other name is a new variable that takes the value.
struct Pattern {
  enum class Kind { Any, Variable, Literal, Variant, Tuple, OneOf };
  Loc loc;
  Kind kind = Kind::Any;  // written as _
  std::string name;            // Variable, Variant
  std::string owner;           // Variant: the Shape in Shape.Circle(r), or ""
  Loc ownerLoc;
  bool hasParts = false;       // Variant: whether it is written with ( )
  ExprPtr literal;             // Literal
  std::vector<Pattern> parts;  // Variant: one per payload value. Tuple: its items. OneOf: a | b
};

// `pattern if guard => value`, or `=> { ... }`. The guard may be null.
struct Arm {
  Pattern pattern;
  ExprPtr guard;
  ValueBlock body;
};

struct Param {
  Ident name;
  std::optional<Type> type;  // left out in a lambda, and always for `self`
};

struct Function {
  Ident name;
  std::vector<TypeParam> typeParams;
  std::vector<Param> params;
  std::optional<Type> returnType;  // empty means void, or unknown if there is a `result`
  Block body;
  ExprPtr result;  // of a lambda fn(x) => result, which has no body
  bool isExtern = false;  // `extern fn` in std/: the body is in src/library.cpp
  bool hasSelf = false;   // a method, whose first parameter is `self`
};

// import shapes.circle as c { area, Circle };
struct ImportStmt {
  std::vector<std::string> path;
  Ident name;  // the last part of the path, or what follows `as`
  bool hasAlias = false;
  std::vector<Ident> names;  // what this file wants to use without the name of the module
  // An import with a list brings only what is in the list, unless `as` asks for more.
  bool bringsModule() const { return names.empty() || hasAlias; }
};
struct LetStmt { Ident name; std::optional<Type> type; ExprPtr init; };
struct ConstStmt { Ident name; std::optional<Type> type; ExprPtr init; };
// `target = value`, or `target op= value` when `compound` is set. The target of the first
// can be a TupleLit of places.
struct AssignStmt {
  struct Compound { BinaryOp op; Loc loc; };
  ExprPtr target, value;
  std::optional<Compound> compound;
};
struct ExprStmt { ExprPtr expr; };
// let (a, b) = init; or let Some(x) = init else { ... }; where the block has to leave.
struct LetPatternStmt {
  Pattern pattern;
  std::optional<Type> type;
  ExprPtr init;
  std::optional<Block> elseBlock;
};
struct WhileStmt { ExprPtr condition; Block body; };
struct WhileLetStmt { Pattern pattern; ExprPtr value; Block body; };
struct ForStmt { Ident name; ExprPtr from, to; Block body; };
// for item in items, or for index, item in items. The item can be a tuple pattern.
struct ForEachStmt { std::optional<Ident> index; Pattern item; ExprPtr items; Block body; };
struct ReturnStmt { ExprPtr value; };  // value may be null
struct BlockStmt { Block body; };
struct BreakStmt {};
struct ContinueStmt {};
struct FnStmt { std::unique_ptr<Function> function; };
struct StructStmt { Ident name; std::vector<TypeParam> typeParams; std::vector<Param> fields; };
struct EnumStmt {
  struct Variant { Ident name; std::vector<Type> payload; };
  Ident name;
  std::vector<TypeParam> typeParams;
  std::vector<Variant> variants;
};
// impl<T> Stack<T> { fn push(self, item: T) { ... } }
struct ImplStmt {
  std::vector<TypeParam> typeParams;
  Type type;
  std::vector<std::unique_ptr<Function>> functions;
};
// interface Ordered { fn compare(self, other: Self) -> int; }, functions without a body
struct InterfaceStmt { Ident name; std::vector<std::unique_ptr<Function>> functions; };

using StmtNode =
    std::variant<ImportStmt, LetStmt, LetPatternStmt, ConstStmt, AssignStmt, ExprStmt, WhileStmt,
                 WhileLetStmt, ForStmt, ForEachStmt, ReturnStmt, BlockStmt, BreakStmt,
                 ContinueStmt, FnStmt, StructStmt, EnumStmt, ImplStmt, InterfaceStmt>;

struct Stmt {
  Loc loc;  // the declared name if there is one, or else the first token
  Range range;
  StmtNode node;
};

}  // namespace loonie::syntax
