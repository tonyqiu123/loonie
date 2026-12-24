// The checker: resolves names, gives every expression a type, rejects programs
// that would go wrong, and builds the typed tree from the syntax tree.
//
// Inference is local. A `let` takes the type of its initializer, and types flow
// up from the leaves of an expression. Function signatures are always written
// out, so checking one body never depends on another. An expected type is passed
// down only to give `nil` and `[]` a type.
//
// The body of a generic function is checked twice. The first time its type
// parameters stand for themselves (Type::Kind::Parameter), which finds every error
// that does not depend on a call. Then each set of type arguments in use gets a copy
// of its own with real types, and only the copies are part of the typed tree.
//
// After an error the checker goes on. The wrong expression gets Type::Kind::Error,
// which fits everywhere, so nobody hears about the same mistake twice.
#pragma once

#include <algorithm>
#include <deque>
#include <format>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#include "check/decision.h"
#include "diagnostics.h"
#include "syntax/syntax.h"
#include "tree.h"

namespace loonie {

class Checker {
 public:
  // In a REPL, names from earlier lines stay visible and may be declared again.
  Checker(TypeTable& types, bool repl) : types_(types), repl_(repl) {}

  // The result can be compiled only if nothing was reported. The checker keeps the
  // program, because later ones can use its generic functions.
  Block check(syntax::Block program, Diagnostics& diagnostics);

  using Scope = std::unordered_map<std::string, Symbol*>;
  // What a call can name: a generic function, a struct, or a variant of an enum.
  struct Callee {
    int declaration;  // its number in declarations_
    int variant = 0;
  };

  // The names known at the top level. Saving and restoring them undoes a
  // program that failed to compile.
  struct Names {
    Scope variables;  // and functions
    std::unordered_map<std::string, int> types;      // the numbers of structs and enums
    std::unordered_map<std::string, int> functions;  // the numbers of generic functions
    std::unordered_map<std::string, std::vector<Callee>> variants;
  };
  const Names& names() const { return names_; }
  void restore(Names names) { names_ = std::move(names); }

  // Checks declarations that every program can use, and that it can replace.
  void addPrelude(syntax::Block program, Diagnostics& diagnostics);

 private:
  using Types = std::vector<const Type*>;

  // A struct, an enum or a generic function. Without type parameters it has one copy,
  // for the empty list of type arguments.
  struct Declaration {
    std::string name;
    Loc loc;
    Types params;  // Kind::Parameter
    // It is one of these.
    const syntax::Function* function = nullptr;
    const syntax::StructStmt* structure = nullptr;
    const syntax::EnumStmt* enumeration = nullptr;
    // What a call takes and gives, written with the type parameters. An enum has a list
    // for each variant, the others have one.
    std::vector<Types> takes = {};
    const Type* gives = nullptr;
    // What was declared at that point. A later copy must not see anything newer.
    std::shared_ptr<const Names> names = {};
    std::map<Types, Symbol*> functions = {};  // the copies, by type arguments
    std::map<Types, const Type*> types = {};
    bool isEndless = false;  // needs copies without end, which has been reported
  };

  // Type parameters have names while the declaration they belong to is checked.
  struct TypeNames {
    const std::vector<syntax::Ident>* names = nullptr;
    Types types;
  };

  // Errors
  void error(Diagnostic diagnostic) {
    if (!isQuiet_) diagnostics_->add(std::move(diagnostic));
  }
  // Reports the error and returns an expression with the error type.
  ExprPtr fail(const syntax::Expr& e, Diagnostic diagnostic);

  // Declarations (declarations.cpp)
  void declareTypes(const syntax::Block& program);
  void declareConstants(const syntax::Block& program);
  void declareConstant(const syntax::ConstStmt& decl);
  void declareFunctions(const syntax::Block& program);
  Symbol* declare(const syntax::Ident& name, const Type* type, Symbol::Kind kind);
  // A variable that the program does not name.
  Symbol* newSymbol(std::string name, const Type* type, Symbol::Kind kind, Loc loc);
  Symbol* lookup(const std::string& name);
  std::shared_ptr<const Names> namesSoFar();
  ExprPtr undefined(const syntax::Expr& e, const std::string& name);

  // Types (types.cpp)
  const Declaration* typeNamed(const std::string& name) const;
  void declareFields(const std::vector<syntax::Param>& fields, Type& type);
  void declareVariants(const std::vector<syntax::EnumStmt::Variant>& variants, Type& type);
  const Type* typeCopy(int number, const Types& args, Loc loc);
  const Type* resolve(const syntax::Type& syntax);
  const Type* resolveNamed(const syntax::Type& syntax);
  Types resolve(const std::vector<syntax::Type>& types);
  const Type* signature(const syntax::Function& fn);

  // Declarations with type parameters and their copies (generics.cpp)
  int newDeclaration(const syntax::Ident& name, const std::vector<syntax::Ident>& typeParams);
  void declareGenericFunction(const syntax::Function& fn);
  Block copies();
  bool acceptsTypeArguments(Declaration& decl, const Types& args, Loc loc);
  Symbol* functionCopy(int number, const Types& args, Loc loc);
  const Type* substitute(const Type* type, const Declaration& decl, const Types& args);
  bool match(const Type* pattern, const Type* type, const Declaration& decl, Types& args);

  // Calls of declarations, and which copy they need (inference.cpp)
  std::optional<Callee> calleeOf(const syntax::Expr& e, const Type* expected);
  std::optional<Callee> variantNamed(const syntax::Expr& e, const std::string& name,
                                     const Type* expected);
  std::optional<Callee> variantOf(int number, const syntax::Ident& name);
  const std::string& nameOf(Callee callee) const;
  bool needsExpectedType(const syntax::Expr& e);
  std::optional<Types> writtenArguments(const Declaration& decl, const syntax::Expr& e);
  ExprPtr unclear(Callee callee, const Types& args, const syntax::Expr& e);
  ExprPtr callOf(Callee callee, const syntax::Expr& name, const std::vector<syntax::ExprPtr>& args,
                 const syntax::Expr& e, const Type* expected);
  ExprPtr valueOf(Callee callee, const syntax::Expr& e, const Type* expected);

  // Statements (statements.cpp)
  // `returnType` is null in a lambda whose result says what it is.
  std::unique_ptr<Function> function(const syntax::Function& fn, const Types& params,
                                     const Type* returnType);
  Block result(const syntax::Expr& e, const Type*& returnType);
  Block statements(const syntax::Block& stmts);
  Block block(const syntax::Block& stmts);
  // The body of a `for`, which may run zero times.
  Block loopBody(const syntax::Block& stmts);
  StmtNode check(const syntax::LetStmt& n, const syntax::Stmt& s);
  StmtNode check(const syntax::ConstStmt& n, const syntax::Stmt& s);
  StmtNode check(const syntax::AssignStmt& n, const syntax::Stmt& s);
  StmtNode check(const syntax::ExprStmt& n, const syntax::Stmt& s);
  StmtNode check(const syntax::IfStmt& n, const syntax::Stmt& s);
  StmtNode check(const syntax::WhileStmt& n, const syntax::Stmt& s);
  StmtNode check(const syntax::ForStmt& n, const syntax::Stmt& s);
  StmtNode check(const syntax::ForEachStmt& n, const syntax::Stmt& s);
  StmtNode check(const syntax::ReturnStmt& n, const syntax::Stmt& s);
  StmtNode check(const syntax::BlockStmt& n, const syntax::Stmt& s);
  StmtNode check(const syntax::BreakStmt& n, const syntax::Stmt& s);
  StmtNode check(const syntax::ContinueStmt& n, const syntax::Stmt& s);
  StmtNode check(const syntax::FnStmt& n, const syntax::Stmt& s);
  StmtNode check(const syntax::StructStmt& n, const syntax::Stmt& s);
  StmtNode check(const syntax::EnumStmt& n, const syntax::Stmt& s);
  StmtNode check(const syntax::IfLetStmt& n, const syntax::Stmt& s);
  StmtNode check(const syntax::WhileLetStmt& n, const syntax::Stmt& s);
  StmtNode check(const syntax::LetElseStmt& n, const syntax::Stmt& s);
  bool canAssign(const Expr& target, Loc loc);

  // Match and patterns (match.cpp, patterns.cpp, lower_match.cpp)
  struct Arm {
    Pattern pattern;
    const syntax::Expr* guardSyntax = nullptr;
    Scope variables = {};  // of the pattern
    ExprPtr guard = {};
    Block body = {};
    bool canComplete = false;  // whether the body can reach its end
    bool isDeclared = false;   // the variables exist before the match, as in let ... else
  };
  Arm startArm(const syntax::Pattern& pattern, const Type* type);
  Pattern check(const syntax::Pattern& p, const Type* type, bool canDeclare = true);
  Pattern checkVariant(const syntax::Pattern& p, const Type* type, bool canDeclare);
  Pattern checkLiteral(const syntax::Expr& e, const Type* type, Loc loc);
  ExprPtr matchValue(const syntax::Match& n, const syntax::Expr& e, const Type* expected,
                     bool isStatement);
  Block matchPattern(const syntax::Pattern& pattern, const syntax::Expr& value,
                     const syntax::Block& body, Block otherwise);
  Block lower(ExprPtr subject, std::vector<Arm> arms, Loc loc, bool isMatch);
  void reportCoverage(const DecisionBuilder& builder, Loc loc, bool isMatch);

  // Expressions (expressions.cpp). `expected` is the type that the surroundings
  // ask for, or null. It is a hint: the caller compares the types.
  ExprPtr inferAllowVoid(const syntax::Expr& e, const Type* expected);
  ExprPtr infer(const syntax::Expr& e, const Type* expected = nullptr);
  ExprPtr expect(const syntax::Expr& e, const Type* want, const std::string& what);
  ExprPtr infer(const syntax::IntLit& n, const syntax::Expr& e, const Type* expected);
  ExprPtr infer(const syntax::FloatLit& n, const syntax::Expr& e, const Type* expected);
  ExprPtr infer(const syntax::BoolLit& n, const syntax::Expr& e, const Type* expected);
  ExprPtr infer(const syntax::CharLit& n, const syntax::Expr& e, const Type* expected);
  ExprPtr infer(const syntax::StringLit& n, const syntax::Expr& e, const Type* expected);
  ExprPtr infer(const syntax::Interpolation& n, const syntax::Expr& e, const Type* expected);
  ExprPtr infer(const syntax::NilLit& n, const syntax::Expr& e, const Type* expected);
  ExprPtr infer(const syntax::Name& n, const syntax::Expr& e, const Type* expected);
  ExprPtr infer(const syntax::Unary& n, const syntax::Expr& e, const Type* expected);
  ExprPtr infer(const syntax::Binary& n, const syntax::Expr& e, const Type* expected);
  ExprPtr infer(const syntax::Index& n, const syntax::Expr& e, const Type* expected);
  ExprPtr infer(const syntax::Slice& n, const syntax::Expr& e, const Type* expected);
  ExprPtr infer(const syntax::Field& n, const syntax::Expr& e, const Type* expected);
  ExprPtr infer(const syntax::ArrayLit& n, const syntax::Expr& e, const Type* expected);
  ExprPtr infer(const syntax::ArrayFill& n, const syntax::Expr& e, const Type* expected);
  ExprPtr infer(const syntax::Lambda& n, const syntax::Expr& e, const Type* expected);
  ExprPtr infer(const syntax::Match& n, const syntax::Expr& e, const Type* expected);
  ExprPtr infer(const syntax::Try& n, const syntax::Expr& e, const Type* expected);
  const Type* binaryType(BinaryOp op, const Type* left, const Type* right, Loc loc);

  // Calls (calls.cpp)
  ExprPtr infer(const syntax::Call& n, const syntax::Expr& e, const Type* expected);
  std::vector<ExprPtr> arguments(const syntax::Call& call, Loc loc, const std::string& name,
                                 const std::vector<const Type*>& params);
  ExprPtr builtinCall(const syntax::Call& call, const syntax::Expr& e, Builtin builtin);
  const Type* builtinResult(Builtin builtin, const syntax::Call& call, std::vector<ExprPtr>& args);
  ExprPtr toInt(const syntax::Expr& e, ExprPtr value);

  TypeTable& types_;
  bool repl_;
  Diagnostics* diagnostics_ = nullptr;  // of the current check()
  std::deque<Symbol> symbols_;          // a deque, so pointers to symbols stay valid
  Names names_;                // the top level
  std::vector<Scope> scopes_;  // the blocks around this point, innermost last
  const Names* visible_ = &names_;           // or older ones, while a copy is made
  std::shared_ptr<const Names> namesSoFar_;  // equal to names_, or null if that changed
  std::vector<const Type*> returnTypes_;  // one per function being checked
  // The top-level functions of the current program.
  std::unordered_map<const syntax::Function*, Symbol*> functions_;

  std::deque<syntax::Block> programs_;
  std::deque<Declaration> declarations_;
  int preludeFile_ = -1;
  // Option and Result from the prelude, or -1.
  int option_ = -1, result_ = -1;
  TypeNames typeNames_;
  // The copies of functions whose bodies are still to be checked.
  struct Copy { int number; Types args; Symbol* symbol; };
  std::vector<Copy> newCopies_;
  bool isQuiet_ = false;  // the same errors have been reported before

  bool inConstant_ = false;  // in the value of a `const`

  // Can control reach the current statement? A return, break or continue turns it
  // off, and the end of an `if` turns it on again if one of the branches got there.
  bool reachable_ = true;
  // The loops around this point within the current function, innermost last.
  // Each entry says whether a `break` leaves that loop.
  std::vector<bool> loops_;
};

// Whether a value of type `got` can stand where `want` is needed. An error type
// always can, because its mistake has already been reported.
inline bool fits(const Type* got, const Type* want) {
  return got == want || got->hasError || want->hasError;
}

inline bool contains(const std::vector<const Type*>& types, const Type* type) {
  return std::ranges::find(types, type) != types.end();
}

inline ExprPtr makeExpr(const syntax::Expr& e, const Type* type, ExprNode node) {
  return std::make_unique<Expr>(Expr{e.loc, e.range, type, std::move(node)});
}

// The help line for a value of type `got` where `want` is needed, or "".
std::string conversionHelp(const Type* want, const Type* got);
// "Pair<int, bool>", or just the name if there are no arguments
std::string withArguments(const std::string& name, const std::vector<const Type*>& args);
// "1 argument", "2 arguments"
inline std::string count(size_t number, std::string_view what) {
  return std::format("{} {}{}", number, what, number == 1 ? "" : "s");
}
// "'f' takes 2 arguments, but got 1"
std::string countMessage(std::string_view name, size_t want, bool orMore, size_t got);

inline Call builtinCallOf(Builtin builtin, ExprPtr first) {
  Call call{Call::Target::Builtin, nullptr, {}, builtin};
  call.args.push_back(std::move(first));
  return call;
}

}  // namespace loonie
