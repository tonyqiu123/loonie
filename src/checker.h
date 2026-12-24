// Type checker: resolves names, gives every expression a type, and rejects
// programs that would go wrong.
//
// Inference is local. A `let` takes the type of its initializer, and types flow
// up from the leaves of an expression. Function signatures are always written
// out, so checking one body never depends on another. An expected type is passed
// down only to give `nil` and `[]` a type.
#pragma once

#include <deque>
#include <string>
#include <unordered_map>
#include <vector>

#include "ast.h"

namespace loonie {

class Checker {
 public:
  // In a REPL, names from earlier lines stay visible and may be declared again.
  Checker(TypeTable& types, bool repl) : types_(types), repl_(repl) {}

  // Fills in Expr::type, Name::symbol, Call::target and Field::slot. Throws
  // CompileError on the first problem.
  void check(Block& program);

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

  void declareStructs(Block& program);
  void declareFunctions(Block& program);

  // Names
  Symbol* declare(Loc loc, const std::string& name, const Type* type, Symbol::Kind kind);
  Symbol* lookup(const std::string& name);
  [[noreturn]] void undefined(Loc loc, const std::string& name);

  // Types
  const Type* resolve(const TypeSyntax& syntax);
  const Type* signature(const Function& fn);
  void functionBody(Function& fn, const Type* type);

  // Statements. Each returns true when control never continues past it, which
  // is how a missing return is found.
  bool statements(Block& block);
  bool block(Block& block);
  bool check(LetStmt& n, Loc loc);
  bool check(AssignStmt& n, Loc loc);
  bool check(ExprStmt& n, Loc loc);
  bool check(IfStmt& n, Loc loc);
  bool check(WhileStmt& n, Loc loc);
  bool check(ForStmt& n, Loc loc);
  bool check(ReturnStmt& n, Loc loc);
  bool check(BlockStmt& n, Loc loc);
  bool check(FnStmt& n, Loc loc);
  bool check(StructStmt& n, Loc loc);
  bool check(BreakStmt& n, Loc loc);
  bool check(ContinueStmt& n, Loc loc);
  bool loopBody(Block& body);

  // Expressions
  const Type* inferAllowVoid(Expr& e, const Type* expected);
  const Type* infer(Expr& e, const Type* expected = nullptr);
  void expect(Expr& e, const Type* want, const std::string& what);
  const Type* infer(IntLit&, Loc, const Type*) { return types_.intType; }
  const Type* infer(FloatLit&, Loc, const Type*) { return types_.floatType; }
  const Type* infer(BoolLit&, Loc, const Type*) { return types_.boolType; }
  const Type* infer(StringLit&, Loc, const Type*) { return types_.stringType; }
  const Type* infer(NilLit& n, Loc loc, const Type* expected);
  const Type* infer(Name& n, Loc loc, const Type* expected);
  const Type* infer(Unary& n, Loc loc, const Type* expected);
  const Type* infer(Binary& n, Loc loc, const Type* expected);
  const Type* binaryType(BinaryOp op, const Type* left, const Type* right, Loc loc);
  const Type* infer(Call& n, Loc loc, const Type* expected);
  const Type* infer(Index& n, Loc loc, const Type* expected);
  const Type* infer(Field& n, Loc loc, const Type* expected);
  const Type* infer(ArrayLit& n, Loc loc, const Type* expected);
  const Type* infer(ArrayFill& n, Loc loc, const Type* expected);
  const Type* infer(Lambda& n, Loc loc, const Type* expected);
  void arguments(Call& call, Loc loc, const std::string& name,
                 const std::vector<const Type*>& params);
  const Type* builtinCall(Call& call, Loc loc, const std::string& name);

  TypeTable& types_;
  bool repl_;
  std::deque<Symbol> symbols_;  // a deque, so pointers to symbols stay valid
  std::vector<Scope> scopes_{1};
  Structs structs_;
  std::vector<const Type*> returnTypes_;  // one per function being checked
  // The loops around this point within the current function, innermost last.
  // Each entry says whether a `break` leaves that loop.
  std::vector<bool> loops_;
};

}  // namespace loonie
