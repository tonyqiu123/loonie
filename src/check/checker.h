// The checker: resolves names, gives every expression a type, rejects programs
// that would go wrong, and builds the typed tree from the syntax tree.
//
// Inference is local. A `let` takes the type of its initializer, and types flow
// up from the leaves of an expression. Function signatures are always written
// out, so checking one body never depends on another. An expected type is passed
// down only to give `nil` and `[]` a type.
//
// After an error the checker goes on. The wrong expression gets Type::Kind::Error,
// which fits everywhere, so nobody hears about the same mistake twice.
#pragma once

#include <deque>
#include <string>
#include <unordered_map>
#include <vector>

#include "diagnostics.h"
#include "syntax/syntax.h"
#include "tree.h"

namespace loonie {

class Checker {
 public:
  // In a REPL, names from earlier lines stay visible and may be declared again.
  Checker(TypeTable& types, bool repl) : types_(types), repl_(repl) {}

  // The result can be compiled only if nothing was reported.
  Block check(const syntax::Block& program, Diagnostics& diagnostics);

  using Scope = std::unordered_map<std::string, Symbol*>;
  using Structs = std::unordered_map<std::string, const Type*>;

  // The names known at the top level. Saving and restoring them undoes a
  // program that failed to compile.
  struct Names {
    Scope variables;
    Structs structs;
  };
  Names names() const { return {scopes_.front(), structs_}; }
  void restore(Names names);

 private:
  // Errors
  void error(Diagnostic diagnostic) { diagnostics_->add(std::move(diagnostic)); }
  // Reports the error and returns an expression with the error type.
  ExprPtr fail(const syntax::Expr& e, Diagnostic diagnostic);

  // Declarations (declarations.cpp)
  void declareStructs(const syntax::Block& program);
  void declareFields(const syntax::StructStmt& decl, Type& type);
  void declareConstants(const syntax::Block& program);
  void declareConstant(const syntax::ConstStmt& decl);
  void declareFunctions(const syntax::Block& program);
  Symbol* declare(const syntax::Ident& name, const Type* type, Symbol::Kind kind);
  // A variable that the program does not name.
  Symbol* newSymbol(std::string name, const Type* type, Symbol::Kind kind, Loc loc);
  Symbol* lookup(const std::string& name);
  ExprPtr undefined(const syntax::Expr& e, const std::string& name);
  const Type* resolve(const syntax::Type& syntax);
  const Type* signature(const syntax::Function& fn);

  // Statements (statements.cpp)
  std::unique_ptr<Function> function(const syntax::Function& fn, const Type* type);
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
  bool canAssign(const Expr& target, Loc loc);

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
  std::vector<Scope> scopes_{1};
  Structs structs_;
  std::vector<const Type*> returnTypes_;  // one per function being checked
  // The top-level functions of the current program.
  std::unordered_map<const syntax::Function*, Symbol*> functions_;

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

inline ExprPtr makeExpr(const syntax::Expr& e, const Type* type, ExprNode node) {
  return std::make_unique<Expr>(Expr{e.loc, e.range, type, std::move(node)});
}

inline Call builtinCallOf(Builtin builtin, ExprPtr first) {
  Call call{Call::Target::Builtin, nullptr, {}, builtin};
  call.args.push_back(std::move(first));
  return call;
}

}  // namespace loonie
