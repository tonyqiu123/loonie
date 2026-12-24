// Compiler: turns the typed tree into register bytecode.
#pragma once

#include <memory>
#include <unordered_map>
#include <vector>

#include "bytecode.h"
#include "tree.h"

namespace loonie {

struct CompilerOptions {
  bool peephole = true;
  bool repl = false;  // keep top-level variables as globals, print the last expression
};

class Compiler {
 public:
  Compiler(Program& program, const TypeTable& types, CompilerOptions options)
      : program_(program), types_(types), options_(options) {}

  // Returns the function that runs the script's top-level statements.
  const Proto* compile(const Block& script);

 private:
  // A jump target that may not be known yet.
  struct Label {
    int position = -1;
    std::vector<int> jumps;  // instructions to patch once it is
  };

  struct Loop {
    Label& breakTarget;
    Label& continueTarget;
  };

  // The state of one function while its body is being compiled.
  struct FunctionState {
    Proto* proto;
    FunctionState* parent;
    int depth;
    Loc loc;
    std::vector<Reg> freeRegisters[2][2] = {};  // by [is a reference][is temporary]
    std::vector<Reg> variables;  // in use, in the order they were taken
    std::vector<Reg> temporaries;
    std::vector<bool> isRef;
    std::unordered_map<const Symbol*, Reg> captureIndex;
    std::vector<Loop> loops;     // innermost last
    std::vector<Label*> exits;  // of the blocks that have one, innermost last
  };

  // Gives back the registers taken since its creation when it leaves scope.
  class RegisterScope {
   public:
    RegisterScope(FunctionState& fn, std::vector<Reg>& inUse)
        : fn_(fn), inUse_(inUse), mark_(inUse.size()) {}
    ~RegisterScope();

   private:
    FunctionState& fn_;
    std::vector<Reg>& inUse_;
    size_t mark_;
  };

  // Functions (functions.cpp)
  int addFunction(const std::string& name);
  void functionBody(int index, const Function& fn);
  void finish(FunctionState& fn);
  void closure(const Function& fn, Reg dst, Loc loc);

  // Emitting
  int emit(Instr instr, Loc loc);
  void emitArgs(const std::vector<Reg>& args, Loc loc);
  void emitJump(Op op, Reg condition, Label& target, Loc loc);
  void bind(Label& label);
  void patch(int jump, int target);

  // Registers, constants and names
  Reg take(bool isRef, bool isTemporary);
  Reg takeVariable(const Type* type) { return take(type->isRef(), false); }
  Reg takeTemporary(const Type* type) { return take(type->isRef(), true); }
  void loadConstant(Reg dst, Value value, const Type* type, Loc loc);
  int typeIndex(const Type* type, int limit, Loc loc);
  bool livesInRegister(const Symbol& symbol) const;
  bool canShareRegister(const Symbol& symbol, const Expr& value) const;
  Reg captureIndex(FunctionState& fn, const Symbol& symbol);
  Reg cellOf(const Symbol& symbol, Loc loc);

  // Statements (statements.cpp)
  void block(const Block& stmts);
  void statements(const Block& stmts);
  void compile(const LetStmt& n, Loc loc);
  template <typename Load>
  void newVariable(Symbol& symbol, Loc loc, Load load);
  void compile(const AssignStmt& n, Loc loc);
  Reg assignedValue(const AssignStmt& n, Instr load);
  void compile(const ExprStmt& n, Loc loc, bool echo = false);
  void compile(const IfStmt& n, Loc loc);
  void compile(const MatchStmt& n, Loc loc);
  void jumpToArm(const MatchStmt& n, Reg subject, std::vector<Label>& arms, Loc loc);
  void compile(const WhileStmt& n, Loc loc);
  void compile(const ForStmt& n, Loc loc);
  void compile(const ReturnStmt& n, Loc loc);
  void compile(const BlockStmt& n, Loc loc);
  void compile(const LeaveStmt& n, Loc loc);
  void compile(const FnStmt& n, Loc loc);
  void compile(const BreakStmt& n, Loc loc);
  void compile(const ContinueStmt& n, Loc loc);
  void loopBody(const Block& body, Label& breakTarget, Label& continueTarget);

  // Expressions (expressions.cpp). value() returns the register that holds the result: the
  // variable's own register if there is one, or else a new temporary.
  Reg value(const Expr& e);
  void valueInto(const Expr& e, Reg dst);
  void jumpIf(const Expr& e, bool when, Label& target);
  static Op arithmeticOp(BinaryOp op, const Type* type);
  void compile(const IntLit& n, const Expr& e, Reg dst);
  void compile(const FloatLit& n, const Expr& e, Reg dst);
  void compile(const BoolLit& n, const Expr& e, Reg dst);
  void compile(const StringLit& n, const Expr& e, Reg dst);
  void compile(const EnumLit& n, const Expr& e, Reg dst);
  void compile(const Name& n, const Expr& e, Reg dst);
  void compile(const Unary& n, const Expr& e, Reg dst);
  void compile(const Binary& n, const Expr& e, Reg dst);
  void compile(const Call& n, const Expr& e, Reg dst);
  void compile(const Index& n, const Expr& e, Reg dst);
  void compile(const Field& n, const Expr& e, Reg dst);
  void compile(const ArrayLit& n, const Expr& e, Reg dst);
  void compile(const ArrayFill& n, const Expr& e, Reg dst);
  void compile(const Lambda& n, const Expr& e, Reg dst);
  void compile(const BlockExpr& n, const Expr& e, Reg dst);
  void builtinCall(const Call& n, const Expr& e, Reg dst);
  void slice(const Type* type, std::vector<Reg> args, Reg dst, Loc loc);
  void print(Reg value, const Type* type, char end, Loc loc);

  Program& program_;
  const TypeTable& types_;
  CompilerOptions options_;
  FunctionState* fn_ = nullptr;
  std::unordered_map<std::string, StringObject*> strings_;
  std::unordered_map<const Type*, StructObject*> emptyVariants_;  // by layout
};

}  // namespace loonie
