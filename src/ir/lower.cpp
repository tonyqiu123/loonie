#include "ir/lower.h"

#include <bit>
#include <format>
#include <unordered_map>

#include "runtime/abi.h"

namespace loonie::ir {
namespace {

using Kind = Type::Kind;
using runtime::Fn;

[[noreturn]] void unsupported(Loc loc, std::string_view what) {
  throw CompileError(loc, std::format("{} not supported by the native backend yet", what),
                     "run it without --native to use the virtual machine");
}

Ty lowered(const Type* type) {
  switch (type->kind) {
    case Kind::Void: return Ty::Void;
    case Kind::Int: return Ty::I64;
    case Kind::Float: return Ty::F64;
    case Kind::Bool: return Ty::Bool;
    default: return Ty::Ref;
  }
}

class Lowering {
 public:
  explicit Lowering(std::shared_ptr<const Source> source) : source_(std::move(source)) {}

  std::unique_ptr<Module> run(const loonie::Block& script) {
    // Functions first, since they can be called before they are declared.
    for (const auto& stmt : script) {
      if (const auto* fn = std::get_if<FnStmt>(&stmt->node)) {
        functions_[fn->symbol] = declare(*fn->function, fn->symbol->type)->index;
      }
    }
    Function* main = module_->addFunction("script");
    main->source = source_;
    module_->entry = main->index;
    begin(main);
    statements(script);
    end();
    return std::move(module_);
  }

 private:
  // --- Functions ---

  Function* declare(const loonie::Function& fn, const Type* type) {
    Function* function = module_->addFunction(fn.name);
    function->source = source_;
    function->loc = fn.loc;
    for (const Type* param : type->params) function->params.push_back(lowered(param));
    function->result = lowered(type->returnType);
    return function;
  }

  void begin(Function* function) {
    function_ = function;
    block_ = function->addBlock();
    locals_.clear();
  }

  void end() {
    if (function_->result == Ty::Void) {
      emit(Op::Return, Ty::Void, {}, 0, function_->loc);
    } else {
      emit(Op::Unreachable, Ty::Void);  // the checker has proved that every path returns
    }
    function_->removeUnreachable();
  }

  void body(Function* function, const loonie::Function& fn) {
    // The script is being lowered when a function comes up, so put its state aside.
    auto saved = std::tuple(function_, block_, std::move(locals_));
    begin(function);
    for (size_t i = 0; i < fn.params.size(); ++i) {
      Ty ty = function->params[i];
      Instr* param = emit(Op::Param, ty, {}, static_cast<int64_t>(i), fn.params[i].loc);
      declareLocal(fn.params[i].symbol, param);
    }
    statements(fn.body);
    end();
    std::tie(function_, block_, locals_) = std::move(saved);
  }

  // --- Building blocks ---

  Instr* emit(Op op, Ty ty, std::vector<Instr*> args = {}, int64_t imm = 0, Loc loc = {}) {
    return function_->append(block_, op, ty, std::move(args), imm, loc);
  }

  Instr* runtimeCall(Fn fn, std::vector<Instr*> args, Loc loc) {
    std::string_view result = runtime::info(fn).result;
    Ty ty = result == "i" ? Ty::I64 : result == "f" ? Ty::F64 : result == "r" ? Ty::Ref : Ty::Void;
    return emit(Op::Runtime, ty, std::move(args), static_cast<int64_t>(fn), loc);
  }

  void jump(Block* target) {
    emit(Op::Jump, Ty::Void);
    connect(block_, target);
  }

  void branch(Instr* condition, Block* yes, Block* no, Loc loc) {
    emit(Op::Branch, Ty::Void, {condition}, 0, loc);
    connect(block_, yes);
    connect(block_, no);
  }

  // Where code goes that follows a return: a block that nothing jumps to. It is
  // dropped at the end of the function.
  void startDeadBlock() { block_ = function_->addBlock(); }

  int addLocal(std::string name, Ty ty) {
    function_->locals.push_back({std::move(name), ty});
    return static_cast<int>(function_->locals.size()) - 1;
  }

  Instr* get(int local, Loc loc) {
    return emit(Op::LocalGet, function_->locals[local].ty, {}, local, loc);
  }
  void set(int local, Instr* value, Loc loc) { emit(Op::LocalSet, Ty::Void, {value}, local, loc); }

  int declareLocal(const Symbol* symbol, Instr* value) {
    if (symbol->captured) unsupported(value->loc, "a variable shared with another function is");
    int local = addLocal(symbol->name, lowered(symbol->type));
    locals_[symbol] = local;
    set(local, value, value->loc);
    return local;
  }

  // --- Statements ---

  void statements(const loonie::Block& stmts) {
    for (const auto& stmt : stmts) {
      std::visit([&](const auto& node) { lower(node, stmt->loc); }, stmt->node);
    }
  }

  void lower(const LetStmt& n, Loc) { declareLocal(n.symbol, value(*n.init)); }

  void lower(const AssignStmt& n, Loc loc) {
    const auto* name = std::get_if<Name>(&n.target->node);
    if (!name) unsupported(loc, "assigning to an item or a field is");
    set(locals_.at(name->symbol), value(*n.value), loc);
  }

  void lower(const ExprStmt& n, Loc) { value(*n.expr); }

  void lower(const IfStmt& n, Loc) {
    Block* yes = function_->addBlock();
    Block* no = function_->addBlock();
    Block* after = n.elseBlock.empty() ? no : function_->addBlock();
    condition(*n.condition, yes, no);
    block_ = yes;
    statements(n.thenBlock);
    jump(after);
    if (!n.elseBlock.empty()) {
      block_ = no;
      statements(n.elseBlock);
      jump(after);
    }
    block_ = after;
  }

  // Loops are built with the test at the bottom and a copy of it in front:
  //
  //   if (test) { preheader; do { body } while (test); }
  //
  // One jump less per round, and code that is moved to the preheader runs only if
  // the body does.
  void lower(const WhileStmt& n, Loc) {
    Block* preheader = function_->addBlock();
    Block* top = function_->addBlock();
    Block* after = function_->addBlock();
    condition(*n.condition, preheader, after);
    block_ = preheader;
    jump(top);
    block_ = top;
    statements(n.body);
    condition(*n.condition, top, after);
    block_ = after;
  }

  void lower(const ForStmt& n, Loc loc) {
    Instr* from = value(*n.from);
    Instr* to = value(*n.to);
    int i = declareLocal(n.symbol, from);
    Block* preheader = function_->addBlock();
    Block* top = function_->addBlock();
    Block* after = function_->addBlock();
    branch(emit(Op::Lt, Ty::Bool, {from, to}, 0, loc), preheader, after, loc);
    block_ = preheader;
    jump(top);
    block_ = top;
    statements(n.body);
    Instr* next = emit(Op::Add, Ty::I64, {get(i, loc), integer(1, loc)}, 0, loc);
    set(i, next, loc);
    branch(emit(Op::Lt, Ty::Bool, {next, to}, 0, loc), top, after, loc);
    block_ = after;
  }

  void lower(const ReturnStmt& n, Loc loc) {
    std::vector<Instr*> result;
    if (n.value) result.push_back(value(*n.value));
    emit(Op::Return, Ty::Void, std::move(result), 0, loc);
    startDeadBlock();
  }

  void lower(const BlockStmt& n, Loc) { statements(n.body); }

  void lower(const FnStmt& n, Loc loc) {
    if (!n.symbol->isTopLevelFunction()) unsupported(loc, "a function inside a function is");
    body(module_->functions[functions_.at(n.symbol)].get(), *n.function);
  }

  void lower(const StructStmt&, Loc) {}

  // --- Expressions ---

  Instr* value(const Expr& e) {
    return std::visit([&](const auto& node) { return lower(node, e); }, e.node);
  }

  // Goes to `yes` or `no`, depending on a bool. &&, || and ! become control flow.
  void condition(const Expr& e, Block* yes, Block* no) {
    if (const auto* unary = std::get_if<Unary>(&e.node)) {
      return condition(*unary->operand, no, yes);  // the only unary bool operator is !
    }
    const auto* binary = std::get_if<Binary>(&e.node);
    if (binary && (binary->op == BinaryOp::And || binary->op == BinaryOp::Or)) {
      Block* second = function_->addBlock();
      if (binary->op == BinaryOp::And) {
        condition(*binary->left, second, no);
      } else {
        condition(*binary->left, yes, second);
      }
      block_ = second;
      return condition(*binary->right, yes, no);
    }
    branch(value(e), yes, no, e.loc);
  }

  Instr* integer(int64_t n, Loc loc) { return emit(Op::Const, Ty::I64, {}, n, loc); }
  Instr* boolean(bool b, Loc loc) { return emit(Op::Const, Ty::Bool, {}, b, loc); }

  Instr* lower(const IntLit& n, const Expr& e) { return integer(n.value, e.loc); }
  Instr* lower(const FloatLit& n, const Expr& e) {
    return emit(Op::Const, Ty::F64, {}, std::bit_cast<int64_t>(n.value), e.loc);
  }
  Instr* lower(const BoolLit& n, const Expr& e) { return boolean(n.value, e.loc); }
  Instr* lower(const StringLit& n, const Expr& e) {
    auto [found, isNew] = strings_.try_emplace(n.value, module_->strings.size());
    if (isNew) module_->strings.push_back(n.value);
    return emit(Op::String, Ty::Ref, {}, found->second, e.loc);
  }
  Instr* lower(const NilLit&, const Expr& e) { return emit(Op::Const, Ty::Ref, {}, 0, e.loc); }

  Instr* lower(const Name& n, const Expr& e) {
    if (n.symbol->isTopLevelFunction()) unsupported(e.loc, "a function used as a value is");
    return get(locals_.at(n.symbol), e.loc);
  }

  Instr* lower(const Unary& n, const Expr& e) {
    Instr* operand = value(*n.operand);
    if (n.op == UnaryOp::Not) return emit(Op::Not, Ty::Bool, {operand}, 0, e.loc);
    return emit(operand->ty == Ty::F64 ? Op::FNeg : Op::Neg, operand->ty, {operand}, 0, e.loc);
  }

  Instr* lower(const Binary& n, const Expr& e) {
    if (n.op == BinaryOp::And || n.op == BinaryOp::Or) {
      int result = addLocal(n.op == BinaryOp::And ? "and" : "or", Ty::Bool);
      Block* yes = function_->addBlock();
      Block* no = function_->addBlock();
      Block* after = function_->addBlock();
      condition(e, yes, no);
      block_ = yes;
      set(result, boolean(true, e.loc), e.loc);
      jump(after);
      block_ = no;
      set(result, boolean(false, e.loc), e.loc);
      jump(after);
      block_ = after;
      return get(result, e.loc);
    }
    Instr* left = value(*n.left);
    Instr* right = value(*n.right);
    if (n.left->type->is(Kind::String)) unsupported(e.loc, "this string operator is");
    bool isFloat = left->ty == Ty::F64;
    auto arithmetic = [&](Op onInts, Op onFloats) {
      return emit(isFloat ? onFloats : onInts, left->ty, {left, right}, 0, e.loc);
    };
    auto compare = [&](Op onInts, Op onFloats, Instr* a, Instr* b) {
      return emit(isFloat ? onFloats : onInts, Ty::Bool, {a, b}, 0, e.loc);
    };
    auto checkDivisor = [&] {
      if (!isFloat) right = emit(Op::CheckNonZero, Ty::I64, {right}, 0, e.loc);
    };
    switch (n.op) {
      case BinaryOp::Add: return arithmetic(Op::Add, Op::FAdd);
      case BinaryOp::Sub: return arithmetic(Op::Sub, Op::FSub);
      case BinaryOp::Mul: return arithmetic(Op::Mul, Op::FMul);
      case BinaryOp::Div: checkDivisor(); return arithmetic(Op::Div, Op::FDiv);
      case BinaryOp::Mod: checkDivisor(); return arithmetic(Op::Mod, Op::Mod);
      case BinaryOp::Lt: return compare(Op::Lt, Op::FLt, left, right);
      case BinaryOp::Le: return compare(Op::Le, Op::FLe, left, right);
      case BinaryOp::Gt: return compare(Op::Lt, Op::FLt, right, left);
      case BinaryOp::Ge: return compare(Op::Le, Op::FLe, right, left);
      case BinaryOp::Eq: return compare(Op::Eq, Op::FEq, left, right);
      default:
        return emit(Op::Not, Ty::Bool, {compare(Op::Eq, Op::FEq, left, right)}, 0, e.loc);
    }
  }

  Instr* lower(const Call& n, const Expr& e) {
    if (n.target == Call::Target::Struct) unsupported(e.loc, "creating a struct is");
    if (n.target == Call::Target::Value) unsupported(e.loc, "calling a function value is");
    std::vector<Instr*> args;
    for (const auto& arg : n.args) args.push_back(value(*arg));
    if (n.target == Call::Target::Builtin) return builtin(n, args, e);
    int callee = functions_.at(std::get<Name>(n.callee->node).symbol);
    return emit(Op::Call, module_->functions[callee]->result, std::move(args), callee, e.loc);
  }

  Instr* builtin(const Call& n, const std::vector<Instr*>& args, const Expr& e) {
    switch (n.builtin) {
      case Builtin::Print:
        for (size_t i = 0; i < args.size(); ++i) {
          print(args[i], n.args[i]->type, e.loc);
          runtimeCall(Fn::PrintChar, {integer(i + 1 == args.size() ? '\n' : ' ', e.loc)}, e.loc);
        }
        return nullptr;
      case Builtin::Int: {
        Instr* checked = emit(Op::CheckFits, Ty::F64, {args[0]}, 0, e.loc);
        return emit(Op::FloatToInt, Ty::I64, {checked}, 0, e.loc);
      }
      case Builtin::Float: return emit(Op::IntToFloat, Ty::F64, {args[0]}, 0, e.loc);
      case Builtin::Sqrt: return emit(Op::FSqrt, Ty::F64, {args[0]}, 0, e.loc);
      case Builtin::Clock: return runtimeCall(Fn::Clock, {}, e.loc);
      default: unsupported(e.loc, "this builtin is");
    }
  }

  void print(Instr* value, const Type* type, Loc loc) {
    switch (type->kind) {
      case Kind::Int: runtimeCall(Fn::PrintInt, {value}, loc); break;
      case Kind::Float: runtimeCall(Fn::PrintFloat, {value}, loc); break;
      case Kind::Bool: runtimeCall(Fn::PrintBool, {value}, loc); break;
      case Kind::String: runtimeCall(Fn::PrintString, {value}, loc); break;
      default: unsupported(loc, std::format("printing {} is", type->name));
    }
  }

  Instr* lower(const Index&, const Expr& e) { unsupported(e.loc, "indexing is"); }
  Instr* lower(const Field&, const Expr& e) { unsupported(e.loc, "reading a field is"); }
  Instr* lower(const ArrayLit&, const Expr& e) { unsupported(e.loc, "creating an array is"); }
  Instr* lower(const ArrayFill&, const Expr& e) { unsupported(e.loc, "creating an array is"); }
  Instr* lower(const Lambda&, const Expr& e) { unsupported(e.loc, "a function value is"); }

  std::shared_ptr<const Source> source_;
  std::unique_ptr<Module> module_ = std::make_unique<Module>();
  Function* function_ = nullptr;  // the function that is being built
  Block* block_ = nullptr;        // where the next instruction goes
  std::unordered_map<const Symbol*, int> locals_;
  std::unordered_map<const Symbol*, int> functions_;
  std::unordered_map<std::string, int64_t> strings_;
};

}  // namespace

std::unique_ptr<Module> lower(const loonie::Block& script, std::shared_ptr<const Source> source) {
  return Lowering(std::move(source)).run(script);
}

}  // namespace loonie::ir
