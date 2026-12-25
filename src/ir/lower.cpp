#include "ir/lower.h"

#include <algorithm>
#include <bit>
#include <format>
#include <span>
#include <unordered_map>
#include <utility>

#include "diagnostics.h"
#include "library.h"
#include "runtime/abi.h"

namespace loonie::ir {
namespace {

using Kind = Type::Kind;
using runtime::Fn;

[[noreturn, maybe_unused]] void unsupported(Loc loc, std::string_view what) {
  throw CompileError(Code::NotInNativeBackend, loc,
                     std::format("{} not supported by the native backend yet", what),
                     "the virtual machine can run it: loonie FILE");
}

bool isBehind(Loc a, Loc b) {
  return a.line > 0 && std::pair(a.line, a.column) > std::pair(b.line, b.column);
}

class Lowering {
 public:
  Lowering(const Sources& sources, bool forDebugger)
      : sources_(sources), forDebugger_(forDebugger) {}

  std::unique_ptr<Module> run(const loonie::Block& script, int file) {
    // Functions and shared variables first, since they can be used before they are
    // declared.
    for (const auto& stmt : script) {
      if (const auto* fn = std::get_if<FnStmt>(&stmt->node)) {
        functions_[fn->symbol] = declare(*fn->function, fn->symbol->type)->index;
      } else if (const auto* let = std::get_if<LetStmt>(&stmt->node)) {
        if (!let->symbol->captured) continue;
        globals_[let->symbol] = static_cast<int>(module_->globals.size());
        module_->globals.push_back({let->symbol->name, let->symbol->type});
      }
    }
    Function* main = module_->addFunction("script");
    main->source = sources_[file];
    module_->entry = main->index;
    Scope scope{.function = main};
    scope_ = &scope;
    begin();
    statements(script);
    end();
    // Printing a value needs the types inside of its type as well.
    for (size_t i = 0; i < module_->types.size(); ++i) {
      const Type* type = module_->types[i];
      if (type->element) module_->typeIndex(type->element);
      for (const FieldInfo& field : type->fields) module_->typeIndex(field.type);
      for (const Variant& variant : type->variants) {
        for (const Type* part : variant.payload) module_->typeIndex(part);
      }
    }
    return std::move(module_);
  }

 private:
  // --- Functions ---

  // The function that is being built.
  struct Scope {
    Function* function;
    Scope* parent = nullptr;
    int depth = 0;
    const Symbol* self = nullptr;       // its own name, if it is a local function
    Instr* closure = nullptr;           // the closure that it was called through
    std::vector<const Symbol*> captures = {};
    std::unordered_map<const Symbol*, int> locals = {};
    struct Loop { Block *next, *after; };  // where continue and break go
    std::vector<Loop> loops = {};
    std::vector<Block*> exits = {};  // behind the blocks that have an exit, innermost last
    std::vector<int> visible = {};   // the variables of the blocks around the current code
    Loc reached = kNoLoc;            // the last place in the source that has code so far
  };

  Function* declare(const loonie::Function& fn, const Type* type) {
    Function* function = module_->addFunction(fn.name);
    function->source = sources_[fn.loc.file];
    function->loc = fn.loc;
    for (const Type* param : type->params) function->params.push_back(lowered(param));
    function->result = lowered(type->returnType);
    return function;
  }

  void begin() { block_ = scope_->function->addBlock(); }

  void end() {
    if (scope_->function->result == Ty::Void) {
      emit(Op::Return, Ty::Void, {}, 0, scope_->function->loc);
    } else {
      emit(Op::Unreachable, Ty::Void);  // the checker has proved that every path returns
    }
    scope_->function->removeUnreachable();
  }

  // Builds the body while the function around it is unfinished, and returns the
  // variables of outer functions that it uses.
  std::vector<const Symbol*> body(Function* function, const loonie::Function& fn, bool isClosure,
                                  const Symbol* self) {
    Scope scope{.function = function, .parent = scope_, .depth = scope_->depth + 1, .self = self};
    Block* outerBlock = block_;
    scope_ = &scope;
    begin();
    std::vector<Instr*> params;
    for (size_t i = 0; i < fn.params.size(); ++i) {
      params.push_back(emit(Op::Param, function->params[i], {}, static_cast<int64_t>(i),
                            fn.params[i]->loc));
    }
    function->isClosure = isClosure;
    if (isClosure) scope.closure = emit(Op::Closure, Ty::Ref, {}, 0, fn.loc);
    for (size_t i = 0; i < fn.params.size(); ++i) {
      int local = declareLocal(fn.params[i], params[i], fn.params[i]->loc);
      function->locals[local].from = kNoLoc;
    }
    statements(fn.body);
    hideLocals(0);
    end();
    if (forDebugger_) copyCaptures();
    for (const Symbol* symbol : scope.captures) {
      function->captureIsRef.push_back(needsCell(symbol) || symbol->type->isRef());
    }
    scope_ = scope.parent;
    block_ = outerBlock;
    return std::move(scope.captures);
  }

  // A function that is not at the top level, as a value.
  Instr* closure(const loonie::Function& fn, const Type* type, const Symbol* self, Loc loc) {
    Function* function = declare(fn, type);
    std::vector<Instr*> captured;
    for (const Symbol* symbol : body(function, fn, true, self)) {
      captured.push_back(shared(symbol, loc));
    }
    if (captured.empty()) return emit(Op::StaticClosure, Ty::Ref, {}, function->index, loc);
    return emit(Op::NewClosure, Ty::Ref, std::move(captured), function->index, loc);
  }

  // --- Building blocks ---

  Instr* emit(Op op, Ty ty, std::vector<Instr*> args = {}, int64_t imm = 0,
              Loc loc = kNoLoc) {
    if (isBehind(loc, scope_->reached)) scope_->reached = loc;
    return scope_->function->append(block_, op, ty, std::move(args), imm, loc);
  }

  // For memory operations. The type tells the optimizer which of them can meet.
  Instr* emitTyped(Op op, Ty ty, std::vector<Instr*> args, const Type* type, Loc loc) {
    Instr* instr = emit(op, ty, std::move(args), 0, loc);
    instr->type = type;
    return instr;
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
  void startDeadBlock() { block_ = scope_->function->addBlock(); }

  int addLocal(std::string name, Ty ty) {
    scope_->function->locals.push_back({std::move(name), ty});
    return static_cast<int>(scope_->function->locals.size()) - 1;
  }

  Instr* get(int local, Loc loc) {
    return emit(Op::LocalGet, scope_->function->locals[local].ty, {}, local, loc);
  }
  void set(int local, Instr* value, Loc loc) { emit(Op::LocalSet, Ty::Void, {value}, local, loc); }

  // --- Variables ---

  // A variable that is both shared with a closure and changed later lives in a cell on
  // the heap. Every other captured variable is simply copied into the closure.
  bool needsCell(const Symbol* symbol) const {
    return symbol->captured && symbol->assigned && !globals_.contains(symbol);
  }

  int declareLocal(const Symbol* symbol, Instr* value, Loc loc) {
    if (needsCell(symbol)) {
      value = emitTyped(Op::NewCell, Ty::Ref, {value}, symbol->type, loc);
    }
    // The condition of a loop is there twice, together with the variables inside of it.
    auto [found, isNew] = scope_->locals.try_emplace(symbol, -1);
    if (isNew) {
      found->second = addLocal(symbol->name, value->ty);
      ir::Local& local = scope_->function->locals.back();
      local.type = symbol->type;
      local.isInCell = needsCell(symbol);
      // Behind its first value, which cannot use it.
      local.from = scope_->reached;
      ++local.from.column;
      scope_->visible.push_back(found->second);
    }
    set(found->second, value, loc);
    return found->second;
  }

  // At the end of a block: all variables but the first `count` are gone.
  void hideLocals(size_t count) {
    for (; scope_->visible.size() > count; scope_->visible.pop_back()) {
      scope_->function->locals[scope_->visible.back()].to = scope_->reached;
    }
  }

  // Makes variables of what is in the closure, so that a debugger finds it. They are set at the
  // start of the function: a copy never changes, and a cell stays the same.
  void copyCaptures() {
    if (scope_->captures.empty()) return;
    Function& function = *scope_->function;
    auto& instrs = function.entry()->instrs;
    auto next = std::ranges::find(instrs, scope_->closure) - instrs.begin() + 1;
    for (size_t i = 0; i < scope_->captures.size(); ++i) {
      const Symbol* symbol = scope_->captures[i];
      Ty ty = needsCell(symbol) ? Ty::Ref : lowered(symbol->type);
      int local = addLocal(symbol->name, ty);
      function.locals[local].type = symbol->type;
      function.locals[local].isInCell = needsCell(symbol);
      Instr* value = function.create(Op::Capture, ty, {scope_->closure}, static_cast<int64_t>(i));
      Instr* set = function.create(Op::LocalSet, Ty::Void, {value}, local);
      for (Instr* instr : {value, set}) {
        instr->block = function.entry();
        instrs.insert(instrs.begin() + next++, instr);
      }
    }
  }

  // The value of a variable that is not global, or its cell if it has one.
  Instr* shared(const Symbol* symbol, Loc loc) {
    if (symbol == scope_->self) return scope_->closure;
    if (symbol->depth == scope_->depth) return get(scope_->locals.at(symbol), loc);
    auto found = std::ranges::find(scope_->captures, symbol);
    if (found == scope_->captures.end()) {
      found = scope_->captures.insert(scope_->captures.end(), symbol);
    }
    Ty ty = needsCell(symbol) ? Ty::Ref : lowered(symbol->type);
    return emit(Op::Capture, ty, {scope_->closure}, found - scope_->captures.begin(), loc);
  }

  Instr* read(const Symbol* symbol, Loc loc) {
    Ty ty = lowered(symbol->type);
    if (symbol->isTopLevelFunction()) {
      return emit(Op::StaticClosure, Ty::Ref, {}, functions_.at(symbol), loc);
    }
    if (auto global = globals_.find(symbol); global != globals_.end()) {
      checkGlobal(Op::CheckGlobal, global->second, loc);
      return emit(Op::GlobalGet, ty, {}, global->second, loc);
    }
    Instr* value = shared(symbol, loc);
    return needsCell(symbol) ? emitTyped(Op::CellGet, ty, {value}, symbol->type, loc) : value;
  }

  void write(const Symbol* symbol, Instr* value, Loc loc) {
    if (auto global = globals_.find(symbol); global != globals_.end()) {
      checkGlobal(Op::CheckGlobalSet, global->second, loc);
      emit(Op::GlobalSet, Ty::Void, {value}, global->second, loc);
    } else if (needsCell(symbol)) {
      emitTyped(Op::CellSet, Ty::Void, {shared(symbol, loc), value}, symbol->type, loc);
    } else {
      set(scope_->locals.at(symbol), value, loc);
    }
  }

  // Functions can run before the let statement of a global. The script itself cannot
  // get ahead of its own statements.
  void checkGlobal(Op op, int global, Loc loc) {
    if (scope_->depth > 0) emit(op, Ty::Void, {}, global, loc);
  }

  // --- Statements ---

  void statements(const loonie::Block& stmts) {
    size_t outer = scope_->visible.size();
    for (const auto& stmt : stmts) {
      std::visit([&](const auto& node) { lower(node, stmt->loc); }, stmt->node);
    }
    hideLocals(outer);
  }

  void lower(const LetStmt& n, Loc loc) {
    Instr* initial = n.init ? value(*n.init)
                            : emit(Op::Const, lowered(n.symbol->type), {}, 0, loc);
    if (auto global = globals_.find(n.symbol); global != globals_.end()) {
      emit(Op::GlobalInit, Ty::Void, {initial}, global->second, loc);
    } else {
      declareLocal(n.symbol, initial, loc);
    }
  }

  void lower(const AssignStmt& n, Loc loc) {
    if (const auto* name = std::get_if<Name>(&n.target->node)) {
      write(name->symbol, value(*n.value), loc);
    } else if (const auto* index = std::get_if<Index>(&n.target->node)) {
      Instr* array = value(*index->object);
      Instr* position = value(*index->index);
      Loc at = n.target->loc;
      const Type* type = index->object->type->element;
      Instr* result = assignedValue(n, [&] {
        return item(array, checkedIndex(array, position, at), type, at);
      });
      storeItem(array, checkedIndex(array, position, at), result, type, at);
    } else {
      const auto& field = std::get<Field>(n.target->node);
      Instr* object = value(*field.object);
      Instr* result = assignedValue(n, [&] {
        return fieldOf(object, field, n.target->type, n.target->loc);
      });
      Instr* set = emit(Op::FieldSet, Ty::Void, {object, result}, field.slot, n.target->loc);
      set->type = field.object->type;
    }
  }

  // What an assignment stores. `load` reads the old value, if the operator needs it.
  template <typename F>
  Instr* assignedValue(const AssignStmt& n, F load) {
    if (!n.compound) return value(*n.value);
    Instr* old = load();
    Instr* amount = value(*n.value);
    return binary(n.compound->op, old, amount, n.target->type, n.compound->loc);
  }

  void lower(const ExprStmt& n, Loc) { value(*n.expr); }

  void lower(const IfStmt& n, Loc) {
    Block* yes = scope_->function->addBlock();
    Block* no = scope_->function->addBlock();
    Block* after = n.elseBlock.empty() ? no : scope_->function->addBlock();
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
    Block* preheader = scope_->function->addBlock();
    Block* top = scope_->function->addBlock();
    Block* after = scope_->function->addBlock();
    condition(*n.condition, preheader, after);
    block_ = preheader;
    jump(top);
    loopBody(n.body, top, after);
    condition(*n.condition, top, after);
    block_ = after;
  }

  // Leaves off in the block that continue jumps to.
  void loopBody(const loonie::Block& stmts, Block* top, Block* after) {
    Block* next = scope_->function->addBlock();
    scope_->loops.push_back({next, after});
    block_ = top;
    statements(stmts);
    jump(next);
    block_ = next;
    scope_->loops.pop_back();
  }

  void lower(const BreakStmt&, Loc) {
    jump(scope_->loops.back().after);
    startDeadBlock();
  }

  void lower(const ContinueStmt&, Loc) {
    jump(scope_->loops.back().next);
    startDeadBlock();
  }

  void lower(const ForStmt& n, Loc loc) {
    Instr* from = value(*n.from);
    Instr* to = value(*n.to);
    size_t outer = scope_->visible.size();
    int i = declareLocal(n.symbol, from, loc);
    scope_->function->locals[i].from = loc;  // the next value is calculated there
    Block* preheader = scope_->function->addBlock();
    Block* top = scope_->function->addBlock();
    Block* after = scope_->function->addBlock();
    branch(emit(Op::Lt, Ty::Bool, {from, to}, 0, loc), preheader, after, loc);
    block_ = preheader;
    jump(top);
    loopBody(n.body, top, after);
    Instr* next = emit(Op::Add, Ty::I64, {get(i, loc), integer(1, loc)}, 0, loc);
    set(i, next, loc);
    branch(emit(Op::Lt, Ty::Bool, {next, to}, 0, loc), top, after, loc);
    hideLocals(outer);
    block_ = after;
  }

  void lower(const ReturnStmt& n, Loc loc) {
    std::vector<Instr*> result;
    if (n.value) result.push_back(value(*n.value));
    emit(Op::Return, Ty::Void, std::move(result), 0, loc);
    startDeadBlock();
  }

  void lower(const BlockStmt& n, Loc) {
    if (!n.hasExit) return statements(n.body);
    Block* after = scope_->function->addBlock();
    scope_->exits.push_back(after);
    statements(n.body);
    scope_->exits.pop_back();
    jump(after);
    block_ = after;
  }

  void lower(const LeaveStmt& n, Loc) {
    jump(scope_->exits[scope_->exits.size() - 1 - n.levels]);
    startDeadBlock();
  }

  void lower(const MatchStmt& n, Loc loc) {
    const Type& type = *n.subject->type;
    Instr* subject = value(*n.subject);
    Block* otherwise = scope_->function->addBlock();
    Block* after = scope_->function->addBlock();
    std::vector<Block*> arms;                                    // by arm
    std::vector<Block*> targets(type.variants.size(), otherwise);  // by variant
    for (const MatchStmt::Arm& arm : n.arms) {
      arms.push_back(scope_->function->addBlock());
      for (int variant : arm.variants) targets[variant] = arms.back();
    }

    if (type.form == EnumForm::Nullable) {
      int empty = type.variants[0].payload.empty() ? 0 : 1;
      Instr* null = emit(Op::Const, Ty::Ref, {}, 0, loc);
      Instr* isEmpty = emit(Op::Eq, Ty::Bool, {subject, null}, 0, loc);
      branch(isEmpty, targets[empty], targets[1 - empty], loc);
    } else {
      bool isObject = type.form == EnumForm::Object;
      Instr* number = isObject ? emit(Op::EnumNumber, Ty::I64, {subject}, 0, loc) : subject;
      jumpToVariant(number, 0, targets, loc);
    }

    for (size_t i = 0; i < arms.size(); ++i) {
      const MatchStmt::Arm& arm = n.arms[i];
      size_t outer = scope_->visible.size();
      block_ = arms[i];
      for (size_t part = 0; part < arm.payload.size(); ++part) {
        const Symbol* symbol = arm.payload[part];
        if (!symbol) continue;
        Instr* content;
        if (type.form == EnumForm::Object) {
          content = emitTyped(Op::EnumGet, lowered(symbol->type), {subject},
                              type.variants[arm.variants[0]].layout, loc);
          content->imm = static_cast<int64_t>(part) + 1;  // behind the number
        } else {
          content = emit(Op::Payload, Ty::Ref, {subject}, 0, loc);
        }
        declareLocal(symbol, content, loc);
      }
      statements(arm.body);
      hideLocals(outer);
      jump(after);
    }
    block_ = otherwise;
    statements(n.otherwise);
    jump(after);
    block_ = after;
  }

  // Goes to targets[number - first] by halving the range until one target is left.
  void jumpToVariant(Instr* number, int first, std::span<Block* const> targets, Loc loc) {
    if (std::ranges::all_of(targets, [&](Block* target) { return target == targets[0]; })) {
      return jump(targets[0]);
    }
    size_t half = targets.size() / 2;
    int middle = first + static_cast<int>(half);
    Block* low = scope_->function->addBlock();
    Block* high = scope_->function->addBlock();
    branch(emit(Op::Lt, Ty::Bool, {number, integer(middle, loc)}, 0, loc), low, high, loc);
    block_ = low;
    jumpToVariant(number, first, targets.first(half), loc);
    block_ = high;
    jumpToVariant(number, middle, targets.subspan(half), loc);
  }

  void lower(const FnStmt& n, Loc loc) {
    if (n.symbol->isTopLevelFunction()) {
      body(module_->functions[functions_.at(n.symbol)].get(), *n.function, false, nullptr);
    } else {
      declareLocal(n.symbol, closure(*n.function, n.symbol->type, n.symbol, loc), loc);
    }
  }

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
      Block* second = scope_->function->addBlock();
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

  Instr* lower(const Name& n, const Expr& e) {
    return read(n.symbol, e.loc);
  }

  Instr* lower(const Unary& n, const Expr& e) {
    Instr* operand = value(*n.operand);
    if (n.op == UnaryOp::Not) return emit(Op::Not, Ty::Bool, {operand}, 0, e.loc);
    return emit(operand->ty == Ty::F64 ? Op::FNeg : Op::Neg, operand->ty, {operand}, 0, e.loc);
  }

  Instr* lower(const Binary& n, const Expr& e) {
    if (n.op == BinaryOp::And || n.op == BinaryOp::Or) {
      int result = addLocal(n.op == BinaryOp::And ? "and" : "or", Ty::Bool);
      Block* yes = scope_->function->addBlock();
      Block* no = scope_->function->addBlock();
      Block* after = scope_->function->addBlock();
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
    return binary(n.op, left, value(*n.right), n.left->type, e.loc);
  }

  // `type` is the type of the operands.
  Instr* binary(BinaryOp op, Instr* left, Instr* right, const Type* type, Loc loc) {
    if (type->is(Kind::String)) {
      if (op == BinaryOp::Add) return runtimeCall(Fn::StringConcat, {left, right}, loc);
      Instr* same = runtimeCall(Fn::StringEqual, {left, right}, loc);
      Instr* differs = emit(Op::Eq, Ty::Bool, {same, integer(0, loc)}, 0, loc);
      return op == BinaryOp::Ne ? differs : emit(Op::Not, Ty::Bool, {differs}, 0, loc);
    }
    bool isFloat = left->ty == Ty::F64;
    auto arithmetic = [&](Op onInts, Op onFloats) {
      return emit(isFloat ? onFloats : onInts, left->ty, {left, right}, 0, loc);
    };
    auto compare = [&](Op onInts, Op onFloats, Instr* a, Instr* b) {
      return emit(isFloat ? onFloats : onInts, Ty::Bool, {a, b}, 0, loc);
    };
    auto checkDivisor = [&] {
      if (!isFloat) right = emit(Op::CheckNonZero, Ty::I64, {right}, 0, loc);
    };
    switch (op) {
      case BinaryOp::Add: return arithmetic(Op::Add, Op::FAdd);
      case BinaryOp::Sub: return arithmetic(Op::Sub, Op::FSub);
      case BinaryOp::Mul: return arithmetic(Op::Mul, Op::FMul);
      case BinaryOp::Div: checkDivisor(); return arithmetic(Op::Div, Op::FDiv);
      case BinaryOp::Mod: checkDivisor(); return arithmetic(Op::Mod, Op::Mod);
      case BinaryOp::BitAnd: return arithmetic(Op::And, Op::And);
      case BinaryOp::BitOr: return arithmetic(Op::Or, Op::Or);
      case BinaryOp::BitXor: return arithmetic(Op::Xor, Op::Xor);
      case BinaryOp::ShiftLeft: return arithmetic(Op::Shl, Op::Shl);
      case BinaryOp::ShiftRight: return arithmetic(Op::Sar, Op::Sar);
      case BinaryOp::ShiftRightZero: return arithmetic(Op::Shr, Op::Shr);
      case BinaryOp::Lt: return compare(Op::Lt, Op::FLt, left, right);
      case BinaryOp::Le: return compare(Op::Le, Op::FLe, left, right);
      case BinaryOp::Gt: return compare(Op::Lt, Op::FLt, right, left);
      case BinaryOp::Ge: return compare(Op::Le, Op::FLe, right, left);
      case BinaryOp::Eq: return compare(Op::Eq, Op::FEq, left, right);
      default:
        return emit(Op::Not, Ty::Bool, {compare(Op::Eq, Op::FEq, left, right)}, 0, loc);
    }
  }

  Instr* lower(const Call& n, const Expr& e) {
    std::vector<Instr*> args;
    if (n.target == Call::Target::Value) args.push_back(value(*n.callee));
    for (const auto& arg : n.args) args.push_back(value(*arg));
    Ty result = lowered(e.type);
    switch (n.target) {
      case Call::Target::Builtin: return builtin(n, args, e);
      case Call::Target::Library: return library(n.library, std::move(args), e);
      case Call::Target::Value: return emit(Op::CallClosure, result, std::move(args), 0, e.loc);
      case Call::Target::TopLevelFunction: {
        int callee = functions_.at(std::get<Name>(n.callee->node).symbol);
        return emit(Op::Call, result, std::move(args), callee, e.loc);
      }
      case Call::Target::Struct: return create(Op::NewStruct, e.type, std::move(args), e.loc);
    }
    return nullptr;
  }

  Instr* library(int number, std::vector<Instr*> args, const Expr& e) {
    for (Instr*& arg : args) arg = bits(arg, e.loc);
    args.insert(args.begin(), integer(number, e.loc));
    args.resize(1 + kMaxLibraryArguments);
    for (Instr*& arg : args) {
      if (!arg) arg = integer(0, e.loc);
    }
    Ty ty = lowered(e.type);
    Fn fn = ty == Ty::F64 ? Fn::LibraryFloat : ty == Ty::Ref ? Fn::LibraryRef : Fn::LibraryInt;
    Instr* result = runtimeCall(fn, std::move(args), e.loc);
    if (libraryFunctions()[number].neverReturns) {
      emit(Op::Unreachable, Ty::Void);
      startDeadBlock();
    }
    if (ty != Ty::Bool) return result;
    Instr* isFalse = emit(Op::Eq, Ty::Bool, {result, integer(0, e.loc)}, 0, e.loc);
    return emit(Op::Not, Ty::Bool, {isFalse}, 0, e.loc);
  }

  Instr* create(Op op, const Type* type, std::vector<Instr*> contents, Loc loc) {
    Instr* object = emit(op, Ty::Ref, std::move(contents), module_->typeIndex(type), loc);
    object->type = type;
    return object;
  }

  Instr* builtin(const Call& n, const std::vector<Instr*>& args, const Expr& e) {
    const Type* first = n.args.empty() ? nullptr : n.args[0]->type;
    switch (n.builtin) {
      case Builtin::Print:
        for (size_t i = 0; i < args.size(); ++i) {
          print(args[i], n.args[i]->type, e.loc);
          runtimeCall(Fn::PrintChar, {integer(i + 1 == args.size() ? '\n' : ' ', e.loc)}, e.loc);
        }
        return nullptr;
      case Builtin::Len: return lengthOf(args[0], first, e.loc);
      case Builtin::Push: push(args[0], args[1], first->element, e.loc); return nullptr;
      case Builtin::Pop: return pop(args[0], first->element, e.loc);
      case Builtin::Str: {
        if (first->kind == Type::Kind::Char) {
          return emit(Op::ByteString, Ty::Ref, {args[0]}, 0, e.loc);
        }
        Instr* value = bits(args[0], e.loc);
        return runtimeCall(Fn::ToString, {value, typeOf(first, e.loc)}, e.loc);
      }
      case Builtin::Int: {
        Instr* checked = emit(Op::CheckFits, Ty::F64, {args[0]}, 0, e.loc);
        return emit(Op::FloatToInt, Ty::I64, {checked}, 0, e.loc);
      }
      case Builtin::Char: return emit(Op::CheckChar, Ty::I64, {args[0]}, 0, e.loc);
      case Builtin::Slice: {
        Instr* to = args.size() == 3 ? args[2] : lengthOf(args[0], first, e.loc);
        Fn fn = first->is(Kind::Array) ? Fn::SliceArray : Fn::SliceString;
        return runtimeCall(fn, {args[0], args[1], to}, e.loc);
      }
      case Builtin::Float: return emit(Op::IntToFloat, Ty::F64, {args[0]}, 0, e.loc);
      case Builtin::Sqrt: return emit(Op::FSqrt, Ty::F64, {args[0]}, 0, e.loc);
      case Builtin::Clock: return runtimeCall(Fn::Clock, {}, e.loc);
    }
    return nullptr;
  }

  Instr* lengthOf(Instr* object, const Type* type, Loc loc) {
    return emit(type->is(Kind::Array) ? Op::ArrayLen : Op::StringLen, Ty::I64, {object}, 0, loc);
  }

  void print(Instr* value, const Type* type, Loc loc) {
    switch (type->kind) {
      case Kind::Int: runtimeCall(Fn::PrintInt, {value}, loc); break;
      case Kind::Float: runtimeCall(Fn::PrintFloat, {value}, loc); break;
      case Kind::Bool: runtimeCall(Fn::PrintBool, {value}, loc); break;
      case Kind::Char: runtimeCall(Fn::PrintChar, {value}, loc); break;
      case Kind::String: runtimeCall(Fn::PrintString, {value}, loc); break;
      default: runtimeCall(Fn::PrintValue, {value, typeOf(type, loc)}, loc); break;
    }
  }

  // For runtime functions that take a value of any type.
  Instr* bits(Instr* value, Loc loc) {
    return value->ty == Ty::F64 ? emit(Op::FloatBits, Ty::I64, {value}, 0, loc) : value;
  }
  Instr* typeOf(const Type* type, Loc loc) { return integer(module_->typeIndex(type), loc); }

  // --- Arrays ---

  // `type` is the type of the item.
  Instr* item(Instr* array, Instr* index, const Type* type, Loc loc) {
    Instr* data = emit(Op::ArrayData, Ty::I64, {array}, 0, loc);
    return emitTyped(Op::ItemGet, lowered(type), {array, data, index}, type, loc);
  }
  void storeItem(Instr* array, Instr* index, Instr* value, const Type* type, Loc loc) {
    Instr* data = emit(Op::ArrayData, Ty::I64, {array}, 0, loc);
    emitTyped(Op::ItemSet, Ty::Void, {array, data, index, value}, type, loc);
  }
  Instr* checkedIndex(Instr* array, Instr* index, Loc loc) {
    Instr* length = emit(Op::ArrayLen, Ty::I64, {array}, 0, loc);
    return emit(Op::CheckIndex, Ty::I64, {index, length}, 0, loc);
  }

  // Written out here and not hidden in the runtime, so that the optimizer sees that
  // only a full array needs a call.
  void push(Instr* array, Instr* value, const Type* type, Loc loc) {
    Instr* length = emit(Op::ArrayLen, Ty::I64, {array}, 0, loc);
    Instr* capacity = emit(Op::ArrayCapacity, Ty::I64, {array}, 0, loc);
    Block* full = scope_->function->addBlock();
    Block* ready = scope_->function->addBlock();
    full->isRare = true;
    branch(emit(Op::Eq, Ty::Bool, {length, capacity}, 0, loc), full, ready, loc);
    block_ = full;
    runtimeCall(Fn::GrowArray, {array, integer(1, loc)}, loc);  // see opt/room.h
    jump(ready);
    block_ = ready;
    storeItem(array, length, value, type, loc);
    Instr* next = emit(Op::Add, Ty::I64, {length, integer(1, loc)}, 0, loc);
    emit(Op::ArraySetLen, Ty::Void, {array, next}, 0, loc);
  }

  Instr* pop(Instr* array, const Type* type, Loc loc) {
    Instr* length = emit(Op::ArrayLen, Ty::I64, {array}, 0, loc);
    length = emit(Op::CheckNotEmpty, Ty::I64, {length}, 0, loc);
    Instr* last = emit(Op::Sub, Ty::I64, {length, integer(1, loc)}, 0, loc);
    Instr* value = item(array, last, type, loc);
    emit(Op::ArraySetLen, Ty::Void, {array, last}, 0, loc);
    return value;
  }

  Instr* lower(const Index& n, const Expr& e) {
    Instr* object = value(*n.object);
    Instr* index = value(*n.index);
    if (n.object->type->is(Kind::String)) {
      Instr* length = emit(Op::StringLen, Ty::I64, {object}, 0, e.loc);
      index = emit(Op::CheckIndex, Ty::I64, {index, length}, 1, e.loc);
      Instr* data = emit(Op::StringData, Ty::I64, {object}, 0, e.loc);
      return emit(Op::StringByte, Ty::I64, {object, data, index}, 0, e.loc);
    }
    // Not the type of `e`: a char that int() has turned into a number is an int there.
    const Type* type = n.object->type->element;
    return item(object, checkedIndex(object, index, e.loc), type, e.loc);
  }

  Instr* lower(const Field& n, const Expr& e) {
    return fieldOf(value(*n.object), n, e.type, e.loc);
  }

  Instr* fieldOf(Instr* object, const Field& n, const Type* type, Loc loc) {
    Instr* field = emit(Op::FieldGet, lowered(type), {object}, n.slot, loc);
    field->type = n.object->type;
    return field;
  }

  Instr* lower(const ArrayLit& n, const Expr& e) {
    std::vector<Instr*> items;
    for (const auto& item : n.items) items.push_back(value(*item));
    return create(Op::NewArray, e.type, std::move(items), e.loc);
  }

  Instr* lower(const ArrayFill& n, const Expr& e) {
    Instr* item = bits(value(*n.value), e.loc);
    Instr* count = value(*n.count);
    Instr* kind = integer(static_cast<int64_t>(e.type->element->itemKind()), e.loc);
    return runtimeCall(Fn::FilledArray, {item, count, kind}, e.loc);
  }

  Instr* lower(const EnumLit& n, const Expr& e) {
    if (e.type->form != EnumForm::Object) {
      if (!n.args.empty()) return value(*n.args[0]);
      bool isIndex = e.type->form == EnumForm::Index;
      return emit(Op::Const, lowered(e.type), {}, isIndex ? n.variant : 0, e.loc);
    }
    const Type* layout = e.type->variants[n.variant].layout;
    if (n.args.empty()) {
      auto [found, isNew] = emptyVariants_.try_emplace(layout, module_->emptyVariants.size());
      if (isNew) module_->emptyVariants.push_back(n.variant);
      Instr* object = emitTyped(Op::EmptyVariant, Ty::Ref, {integer(n.variant, e.loc)},
                                layout, e.loc);
      object->imm = found->second;
      return object;
    }
    std::vector<Instr*> fields = {integer(n.variant, e.loc)};
    for (const auto& arg : n.args) fields.push_back(value(*arg));
    return create(Op::NewStruct, layout, std::move(fields), e.loc);
  }

  Instr* lower(const BlockExpr& n, const Expr&) {
    statements(n.stmts);
    return n.value ? value(*n.value) : nullptr;
  }

  Instr* lower(const Lambda& n, const Expr& e) {
    return closure(*n.function, e.type, nullptr, e.loc);
  }

  const Sources& sources_;
  bool forDebugger_;
  std::unique_ptr<Module> module_ = std::make_unique<Module>();
  Scope* scope_ = nullptr;
  Block* block_ = nullptr;  // where the next instruction goes
  std::unordered_map<const Symbol*, int> functions_;
  std::unordered_map<const Symbol*, int> globals_;
  std::unordered_map<std::string, int64_t> strings_;
  std::unordered_map<const Type*, int64_t> emptyVariants_;  // by layout, the index in the module
};

}  // namespace

std::unique_ptr<Module> lower(const loonie::Block& script, const Sources& sources, int file,
                              bool forDebugger) {
  return Lowering(sources, forDebugger).run(script, file);
}

}  // namespace loonie::ir
