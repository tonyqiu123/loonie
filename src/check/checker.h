// The checker: resolves names, gives every expression a type, rejects programs
// that would go wrong, and builds the typed tree from the syntax tree.
//
// Inference is local. A `let` takes the type of its initializer, and types flow
// up from the leaves of an expression. Function signatures are always written
// out, so checking one body never depends on another. An expected type is passed
// down only to give `[]`, `None` and short functions a type.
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
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

#include "check/decision.h"
#include "check/uses.h"
#include "diagnostics.h"
#include "syntax/syntax.h"
#include "tree.h"

namespace loonie {

class Checker {
 public:
  // In a REPL, names from earlier lines stay visible and may be declared again.
  Checker(TypeTable& types, bool repl) : types_(types), repl_(repl) {}

  // The result can be compiled only if nothing was reported. The checker keeps the
  // program, because later ones can use its generic functions. `imports` has the numbers
  // from addModule() for the imports of the program, in their order.
  Block check(syntax::Block program, const std::vector<int>& imports, Diagnostics& diagnostics);

  // Declares what is in a file that others import, and returns its number. Only a file of
  // the standard library can have external functions.
  int addModule(syntax::Block program, const std::vector<int>& imports, bool isStandard,
                Diagnostics& diagnostics);
  // Checks the functions of the files that were added since the last time. This has to wait
  // for all of the files, because each one can have methods that the others call.
  void checkModules(Diagnostics& diagnostics);

  // From now on, writes down what every name stands for.
  void recordIn(Uses& uses) { uses_ = &uses; }

  // Also checks the functions of the standard library that nobody uses.
  void distrustLibrary() { trustsLibrary_ = false; }

  // Checks declarations that every program can use, and that it can replace.
  void addPrelude(std::vector<syntax::Block> files, Diagnostics& diagnostics);

  using Scope = std::unordered_map<std::string, Symbol*>;
  // What a call can name: a generic function, a struct, or a variant of an enum.
  struct Callee {
    int declaration;  // its number in declarations_
    int variant = 0;
    bool operator==(const Callee&) const = default;
  };

  // The names known at the top level of a file. Saving and restoring them undoes a
  // program that failed to compile.
  struct Names {
    Scope variables;  // and functions
    std::unordered_map<std::string, int> types;      // the numbers of structs and enums
    std::unordered_map<std::string, int> functions;  // the numbers of generic functions
    std::unordered_map<std::string, std::vector<Callee>> variants;
    std::unordered_map<std::string, std::vector<int>> methods;  // all functions in impls
    std::unordered_map<std::string, int> interfaces;
    std::map<std::string, std::shared_ptr<const Names>> imports;
  };
  const Names& names() const { return names_; }
  void restore(Names names);
  // What the imports so far are called.
  std::set<std::string> imported() const;

 private:
  using Types = std::vector<const Type*>;

  // A struct, an enum, a generic function or a function in an impl. Without type
  // parameters it has one copy, for the empty list of type arguments.
  struct Declaration {
    std::string name;
    Loc loc;
    std::vector<syntax::TypeParam> typeParams;  // those of an impl first
    Types params;                           // Kind::Parameter, one for each of them
    // It is one of these.
    const syntax::Function* function = nullptr;
    const syntax::StructStmt* structure = nullptr;
    const syntax::EnumStmt* enumeration = nullptr;
    // In `impl<T> Stack<T> { fn push(self, x: T) }`: the type Stack<T>, and how many of
    // the parameters belong to the impl.
    const Type* self = nullptr;
    size_t selfParams = 0;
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
    std::vector<syntax::TypeParam> names;
    Types types;
  };

  // Errors
  void error(Diagnostic diagnostic) {
    if (!isQuiet_) diagnostics_->add(std::move(diagnostic));
  }
  // Reports the error and returns an expression with the error type.
  ExprPtr fail(const syntax::Expr& e, Diagnostic diagnostic);

  // What the names stand for (uses.cpp). These do nothing if nobody wants to know, or in
  // a part that is checked for the second time.
  void record(Declared::Kind kind, const syntax::Ident& name, std::string text);
  void recordFunction(const syntax::Function& fn, const Types& params, const Type* returnType,
                      Declared::Kind kind = Declared::Kind::Function);
  void recordType(const Declaration& decl);
  void recordUse(Loc name, Loc declaration);
  void recordUse(Loc name, Callee callee);
  Loc variantLoc(Callee variant) const;
  // The help line for a name that means nothing here, see suggest().
  std::string suggestFor(const syntax::Ident& missing, const Candidates& known);

  // Imports (imports.cpp)
  void declareImports(const syntax::Block& program, const std::vector<int>& numbers);
  void useWithoutModule(const syntax::Ident& ident, const std::string& module,
                        const Names& from);
  void unknownInModule(Loc loc, const std::string& module, const Names& names,
                       const std::string& name);
  // An imported file whose functions have not been checked yet.
  struct Module {
    const syntax::Block* program;
    bool isStandard;
    Names names;
  };
  // Calls `visit` while the names of a module are the ones at the top level, and gives them
  // back as they are then.
  Names inModule(Names names, bool isStandard, const std::function<void()>& visit);
  // What a file gives to those that import it.
  Names exports(int file) const;
  // The names of a module, or for "" the ones that are visible here.
  const Names& namesIn(const std::string& module) const;
  // A program can declare the names of the prelude again.
  bool isPrelude(Loc loc) const { return loc.file <= lastPreludeFile_; }

  // Names that start with _ (privacy.cpp)
  bool isVisible(const std::string& name, Loc declared, Loc used) const;
  bool mayUse(const syntax::Ident& name, Loc declared, const std::string& owner);
  bool mayUseFields(const Declaration& decl, Loc used, bool isPattern);

  // Declarations (declarations.cpp)
  void declareNames(const syntax::Block& program, const std::vector<int>& imports);
  void declareTypes(const syntax::Block& program);
  void declareConstants(const syntax::Block& program);
  void declareConstant(const syntax::ConstStmt& decl);
  void declareFunctions(const syntax::Block& program);
  void declareExtern(const syntax::Function& fn);
  Symbol* declare(const syntax::Ident& name, const Type* type, Symbol::Kind kind);
  // A variable that the program does not name.
  Symbol* newSymbol(std::string name, const Type* type, Symbol::Kind kind, Loc loc);
  Symbol* lookup(const std::string& name);
  Symbol* lookup(const syntax::Name& name);
  std::shared_ptr<const Names> namesSoFar();
  ExprPtr undefined(const syntax::Expr& e, const syntax::Name& name);

  // Types (types.cpp)
  const Declaration* typeNamed(const std::string& name, const std::string& module = "") const;
  void declareFields(const std::vector<syntax::Param>& fields, Type& type);
  void declareVariants(const std::vector<syntax::EnumStmt::Variant>& variants, Type& type);
  void completeType(Declaration& decl, int number);
  bool canExist(const Type* type, Types& asking);
  int tupleOf(size_t size, Loc loc);
  const Type* typeCopy(int number, const Types& args, Loc loc);
  const Type* resolve(const syntax::Type& syntax);
  const Type* resolveNamed(const syntax::Type& syntax);
  Types resolve(const std::vector<syntax::Type>& types);
  const Type* signature(const syntax::Function& fn, const Type* self = nullptr);

  // Declarations with type parameters and their copies (generics.cpp)
  int newDeclaration(const syntax::Ident& name, std::vector<syntax::TypeParam> typeParams);
  void declareGenericFunction(const syntax::Function& fn);
  void checkBody(Declaration& decl);
  Block copies();
  bool acceptsTypeArguments(Declaration& decl, const Types& args, Loc loc);
  Symbol* functionCopy(int number, const Types& args, Loc loc);
  const Type* substitute(const Type* type, const Declaration& decl, const Types& args);
  bool match(const Type* pattern, const Type* type, const Declaration& decl, Types& args,
             bool isHint = false);

  // Functions in impls (methods.cpp)
  void declareMethods(const syntax::ImplStmt& impl);
  bool canDeclareMethod(const syntax::Function& fn, const Type* self);
  int methodOf(const Type* self, const std::string& name);
  int plainMethodOf(const Type* self, const std::string& name);
  // A call that the program does not write out. The object is the first argument.
  ExprPtr callMethod(int number, std::vector<ExprPtr> args, const syntax::Expr& e);
  std::optional<Callee> functionOf(const syntax::Name& type, const syntax::Ident& name);
  ExprPtr fieldOf(ExprPtr object, const syntax::Field& n, const syntax::Expr& e, bool isCall);

  // Interfaces (interfaces.cpp)
  struct Interface {
    std::string name;
    Loc loc;
    const syntax::InterfaceStmt* syntax;
    std::vector<int> functions;  // numbers in declarations_
  };
  void declareInterfaces(const syntax::Block& program);
  void declareInterfaceFunctions();
  void declareBounds(const syntax::TypeParam& param, const Type* type);
  const Type* signatureFor(int method, const Type* self);
  bool isPlainEnumInterface(const Interface& interface) const;
  bool isPlainEnum(const Type* type) const;
  int missingFor(const Type* type, const Interface& interface);
  bool fitsInterface(const Type* type, int interface);
  std::string whyNot(const Type* type, const Interface& interface);
  // Whether the type arguments have what the declaration asks for. Null ones are skipped.
  bool fitsBounds(const Declaration& decl, const Types& args);
  bool checkBounds(const Declaration& decl, const Types& args, Loc loc);

  // Calls of declarations, and which copy they need (inference.cpp)
  std::optional<Callee> calleeOf(const syntax::Expr& e, const Type* expected);
  std::optional<Callee> variantNamed(const syntax::Expr& e, const syntax::Name& name,
                                     const Type* expected);
  std::optional<Callee> variantOf(int number, const syntax::Ident& name);
  const std::string& nameOf(Callee callee) const;
  bool needsExpectedType(const syntax::Expr& e);
  std::optional<Types> writtenArguments(const Declaration& decl, const syntax::Expr& e);
  // Whether the arguments of a call fit, and what they say about the type parameters.
  // The object of a method call is the first of `args`.
  bool checkArguments(Callee callee, const std::vector<syntax::ExprPtr>& argSyntax,
                      const Types& hints, Types& known, std::vector<ExprPtr>& args);
  ExprPtr unclear(Callee callee, const Types& args, const syntax::Expr& e);
  ExprPtr callOf(Callee callee, const syntax::Expr& name, const std::vector<syntax::ExprPtr>& args,
                 const syntax::Expr& e, const Type* expected, ExprPtr self = nullptr);
  ExprPtr valueOf(Callee callee, const syntax::Expr& e, const Type* expected);

  // Statements (statements.cpp)
  // `returnType` is null in a lambda whose result says what it is.
  std::unique_ptr<Function> function(const syntax::Function& fn, const Types& params,
                                     const Type* returnType);
  Block result(const syntax::Expr& e, const Type*& returnType);
  // Adds something that comes behind the statements and can see their variables.
  using Rest = std::function<Block()>;
  Block statements(std::span<const syntax::StmtPtr> stmts, const Rest& last = {});
  Block block(const syntax::Block& stmts);
  // The body of a `for`, which may run zero times.
  Block loopBody(const syntax::Block& stmts);
  StmtNode check(const syntax::ImportStmt& n, const syntax::Stmt& s);
  StmtNode check(const syntax::LetStmt& n, const syntax::Stmt& s);
  StmtNode check(const syntax::ConstStmt& n, const syntax::Stmt& s);
  StmtNode check(const syntax::AssignStmt& n, const syntax::Stmt& s);
  StmtNode check(const syntax::ExprStmt& n, const syntax::Stmt& s);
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
  StmtNode check(const syntax::ImplStmt& n, const syntax::Stmt& s);
  StmtNode check(const syntax::InterfaceStmt& n, const syntax::Stmt& s);
  StmtNode check(const syntax::WhileLetStmt& n, const syntax::Stmt& s);

  // Assignments (assignment.cpp)
  struct Place {
    const syntax::Expr* syntax;
    ExprPtr target = {};
    const Type* type = nullptr;  // of the value, or null after an error
    // For x[i] = v that stands for x.set(i, v): `target` is only x.
    int set = -1;
    ExprPtr index = {};
  };
  bool canAssign(const Expr& target, Loc loc);
  Place placeOf(const syntax::Expr& e, Loc loc);
  StmtNode store(Place place, ExprPtr value);
  StmtNode assignTuple(const syntax::AssignStmt& n, const syntax::TupleLit& target,
                       const syntax::Stmt& s);
  StmtNode changeItem(Place place, const syntax::AssignStmt& n, const syntax::Stmt& s);

  // Things with items (containers.cpp)
  bool usesMethods(const Type* type) const;
  int itemMethod(const Type* type, const std::string& name, size_t params);
  ExprPtr lengthOf(ExprPtr object, const syntax::Expr& e);
  ExprPtr itemOf(ExprPtr object, const syntax::Index& n, const syntax::Expr& e);
  ExprPtr callItem(ExprPtr object, ExprPtr index, const syntax::Expr& e);
  StmtNode loopOverCalls(const syntax::ForEachStmt& n, ExprPtr items);

  // if and match (branches.cpp)
  struct Branch {
    Loc loc;
    const syntax::ValueBlock* block;  // null for an `if` without an else
    // Opens a scope with the variables of its pattern, if it has one.
    std::function<void()> open = {};
  };
  using Combine = std::function<Block(std::vector<Block>)>;  // makes one statement of the bodies
  ExprPtr choose(const syntax::Expr& e, std::span<const Branch> branches, const Type* expected,
                 bool isStatement, const Combine& combine);
  ExprPtr ifValue(const syntax::If& n, const syntax::Expr& e, const Type* expected,
                  bool isStatement);
  ExprPtr matchValue(const syntax::Match& n, const syntax::Expr& e, const Type* expected,
                     bool isStatement);
  bool neverReturns(const syntax::Expr& e);
  StmtNode asStatement(const syntax::Expr& e);

  // Patterns (match.cpp, patterns.cpp, lower_match.cpp)
  enum class MatchForm { Match, Condition, Let };
  struct Arm {
    Pattern pattern;
    const syntax::Expr* guardSyntax = nullptr;
    Scope variables = {};  // of the pattern
    ExprPtr guard = {};
    Block body = {};
    bool isDeclared = false;  // the variables exist before the match
  };
  Arm startArm(const syntax::Pattern& pattern, const Type* type);
  Pattern check(const syntax::Pattern& p, const Type* type, bool canDeclare = true);
  Pattern checkVariant(const syntax::Pattern& p, const Type* type, bool canDeclare);
  Pattern checkTuple(const syntax::Pattern& p, const Type* type, bool canDeclare);
  Pattern checkLiteral(const syntax::Expr& e, const Type* type, Loc loc);
  // Declares the variables of the pattern in the current scope. Without `otherwise` the
  // pattern has to fit every value.
  Block check(const syntax::LetPatternStmt& n, Loc loc, const Rest& rest);
  Block takeApart(const syntax::Pattern& pattern, ExprPtr value, std::optional<Block> otherwise,
                  Symbol::Kind kind, const Rest& rest);
  Block takeApartGlobals(std::vector<Arm> arms, ExprPtr value, Loc loc, MatchForm form);
  Block lower(ExprPtr subject, std::vector<Arm> arms, Loc loc, MatchForm form);
  void reportCoverage(const DecisionBuilder& builder, Loc loc, MatchForm form);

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
  ExprPtr infer(const syntax::Name& n, const syntax::Expr& e, const Type* expected);
  ExprPtr infer(const syntax::Unary& n, const syntax::Expr& e, const Type* expected);
  ExprPtr infer(const syntax::Binary& n, const syntax::Expr& e, const Type* expected);
  ExprPtr infer(const syntax::Index& n, const syntax::Expr& e, const Type* expected);
  ExprPtr infer(const syntax::Slice& n, const syntax::Expr& e, const Type* expected);
  ExprPtr infer(const syntax::Field& n, const syntax::Expr& e, const Type* expected);
  ExprPtr infer(const syntax::ArrayLit& n, const syntax::Expr& e, const Type* expected);
  ExprPtr infer(const syntax::TupleLit& n, const syntax::Expr& e, const Type* expected);
  ExprPtr infer(const syntax::ArrayFill& n, const syntax::Expr& e, const Type* expected);
  ExprPtr infer(const syntax::Lambda& n, const syntax::Expr& e, const Type* expected);
  ExprPtr infer(const syntax::If& n, const syntax::Expr& e, const Type* expected);
  ExprPtr infer(const syntax::Match& n, const syntax::Expr& e, const Type* expected);
  ExprPtr infer(const syntax::Try& n, const syntax::Expr& e, const Type* expected);

  ExprPtr libraryCall(const Symbol& symbol, const syntax::Call& call, const syntax::Expr& e);

  // A call of assert with a message or a comparison (assertions.cpp)
  static bool explainsFailure(const syntax::Call& call);
  ExprPtr assertion(const syntax::Call& call, const syntax::Expr& e);

  // Operators (operators.cpp)
  // `left op right`, for all operators but && and ||.
  ExprPtr combine(BinaryOp op, ExprPtr left, ExprPtr right, const syntax::Expr& e);
  const Type* binaryType(BinaryOp op, const Type* left, const Type* right, Loc loc);
  int comparisonMethod(BinaryOp op, const Type* type);
  ExprPtr compareWith(int method, BinaryOp op, ExprPtr left, ExprPtr right, const syntax::Expr& e);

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
  Uses* uses_ = nullptr;
  std::deque<Symbol> symbols_;          // a deque, so pointers to symbols stay valid
  Names names_;                // the top level
  std::vector<Scope> scopes_;  // the blocks around this point, innermost last
  const Names* visible_ = &names_;           // or older ones, while a copy is made
  std::shared_ptr<const Names> namesSoFar_;  // equal to names_, or null if that changed
  // One per function being checked. Null for `fn(x) => e`, if nobody expects a certain type,
  // and unknown in a lambda with a block until its first return.
  std::vector<const Type*> returnTypes_;
  // The top-level functions of the current program, and the numbers of those that are
  // compiled in copies.
  std::unordered_map<const syntax::Function*, Symbol*> functions_;
  std::unordered_map<const syntax::Function*, int> declared_;

  std::deque<syntax::Block> programs_;
  std::deque<Declaration> declarations_;
  std::deque<Interface> interfaces_;
  std::unordered_map<const Type*, std::vector<int>> bounds_;  // interfaces of type parameters
  std::set<std::pair<const Type*, int>> asking_;              // what fitsInterface() is asking
  std::map<size_t, int> tuples_;                 // the numbers of their declarations, by size
  std::deque<syntax::StructStmt> tupleSyntax_;
  std::set<int> moduleFiles_;  // the imported ones
  int lastPreludeFile_ = -1;  // they are the first files of a session
  Names prelude_;  // what every file starts with
  std::vector<std::shared_ptr<const Names>> modules_;
  std::vector<Module> newModules_;
  // About the file being checked. In a module, functions get compiled only if somebody
  // uses them.
  bool isModule_ = false, isStandard_ = false;
  bool trustsLibrary_ = true;
  // Option and Result from the prelude, or -1.
  int option_ = -1, result_ = -1;
  int compared_ = -1;  // the function _compared, see assertions.cpp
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

// The places in the pattern that name a variable.
std::vector<Symbol**> variablesOf(Pattern& pattern);

inline ExprPtr makeExpr(const syntax::Expr& e, const Type* type, ExprNode node) {
  return std::make_unique<Expr>(Expr{e.loc, e.range, type, std::move(node)});
}

// Stands for an expression whose mistake has been reported. Nobody compiles it.
inline ExprPtr placeholder(const syntax::Expr& e, const Type* type) {
  return makeExpr(e, type, BlockExpr{});
}

// Whether `param` occurs in `type`, as T in [T].
bool mentions(const Type* type, const Type* param);
// The help line for a value of type `got` where `want` is needed, or "".
std::string conversionHelp(const Type* want, const Type* got);
// "Pair<int, bool>", or just the name if there are no arguments. Without a name it is the
// tuple "(int, bool)".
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
