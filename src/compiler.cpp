#include "compiler.h"

#include <format>
#include <utility>

#include "diagnostics.h"
#include "peephole.h"

namespace loonie {
namespace {

using Kind = Type::Kind;

Op arithmeticOp(BinaryOp op, const Type* type) {
  bool isFloat = type->is(Kind::Float);
  switch (op) {
    case BinaryOp::Add:
      return type->is(Kind::String) ? Op::CONCAT : isFloat ? Op::ADD_F : Op::ADD_I;
    case BinaryOp::Sub: return isFloat ? Op::SUB_F : Op::SUB_I;
    case BinaryOp::Mul: return isFloat ? Op::MUL_F : Op::MUL_I;
    case BinaryOp::Div: return isFloat ? Op::DIV_F : Op::DIV_I;
    case BinaryOp::Mod: return Op::MOD_I;
    case BinaryOp::Lt:
    case BinaryOp::Gt: return isFloat ? Op::LT_F : Op::LT_I;
    case BinaryOp::Le:
    case BinaryOp::Ge: return isFloat ? Op::LE_F : Op::LE_I;
    default: return type->is(Kind::String) ? Op::EQ_S : isFloat ? Op::EQ_F : Op::EQ_I;
  }
}

}  // namespace

// --- Functions ---

const Proto* Compiler::compile(const Block& script, std::shared_ptr<const Source> source) {
  source_ = std::move(source);
  // Decide first where everything at the top level lives, because functions can
  // use names that are declared further down.
  for (const auto& stmt : script) {
    if (const auto* let = std::get_if<LetStmt>(&stmt->node)) {
      Symbol& symbol = *let->symbol;
      if (!symbol.captured && !options_.repl) continue;  // a register is enough
      symbol.global = true;
      symbol.slot = static_cast<int>(program_.globals.size());
      if (symbol.slot > 0xffff) {
        throw CompileError(Code::ProgramTooLarge, stmt->loc, "too many global variables");
      }
      program_.globals.push_back({symbol.name, symbol.type->isRef()});
    } else if (const auto* fn = std::get_if<FnStmt>(&stmt->node)) {
      fn->symbol->slot = addFunction(fn->function->name);
    }
  }

  int index = addFunction("script");
  FunctionState state{.proto = program_.functions[index].get(), .parent = nullptr, .depth = 0};
  fn_ = &state;
  for (const auto& stmt : script) {
    RegisterScope temporaries(state, state.temporaries);
    const auto* last = std::get_if<ExprStmt>(&stmt->node);
    if (last && options_.repl && stmt == script.back()) {
      compile(*last, stmt->loc, true);
    } else {
      std::visit([&](const auto& node) { compile(node, stmt->loc); }, stmt->node);
    }
  }
  finish(state);
  return state.proto;
}

int Compiler::addFunction(const std::string& name) {
  if (program_.functions.size() > 0xffff) {
    throw CompileError(Code::ProgramTooLarge, {}, "too many functions");
  }
  auto proto = std::make_unique<Proto>();
  proto->name = name;
  proto->source = source_;
  program_.functions.push_back(std::move(proto));
  return static_cast<int>(program_.functions.size()) - 1;
}

void Compiler::functionBody(int index, const Function& fn) {
  FunctionState state{.proto = program_.functions[index].get(),
                      .parent = fn_,
                      .depth = fn_->depth + 1,
                      .loc = fn.loc};
  fn_ = &state;
  // The caller puts argument i in register i, and the first registers handed
  // out are 0, 1, 2 and so on.
  state.proto->paramCount = static_cast<int>(fn.params.size());
  for (Symbol* param : fn.params) param->slot = takeVariable(param->type);
  for (Symbol* param : fn.params) {
    if (!param->needsCell()) continue;
    Reg cell = take(true, false);
    emit(Instr::abc(Op::NEW_CELL, cell, param->slot, param->type->isRef()), param->loc);
    param->slot = cell;
  }
  statements(fn.body);
  finish(state);
  fn_ = state.parent;
}

void Compiler::finish(FunctionState& fn) {
  // In a function with a return type this is never reached, but it gives a jump
  // to the end of the body somewhere to land.
  emit(Instr::abc(Op::RETURN_VOID), fn.loc);
  for (int reg = 0; reg < fn.proto->registerCount; ++reg) {
    if (!fn.isRef[reg]) continue;
    fn.proto->refRegisters.push_back(static_cast<Reg>(reg));
    if (reg >= fn.proto->paramCount) fn.proto->clearOnEntry.push_back(static_cast<Reg>(reg));
  }
  if (options_.peephole) runPeephole(*fn.proto);
}

void Compiler::closure(const Function& fn, Reg dst, Loc loc) {
  int index = addFunction(fn.name);
  functionBody(index, fn);
  emit(Instr::abx(Op::CLOSURE, dst, index), loc);
}

// --- Emitting ---

int Compiler::emit(Instr instr, Loc loc) {
  fn_->proto->code.push_back(instr);
  fn_->proto->locs.push_back(loc);
  return static_cast<int>(fn_->proto->code.size()) - 1;
}

void Compiler::emitArgs(const std::vector<Reg>& args, Loc loc) {
  auto arg = [&](size_t i) { return i < args.size() ? args[i] : kNoReg; };
  for (size_t i = 0; i < args.size(); i += 3) {
    emit(Instr::abc(Op::ARGS, arg(i), arg(i + 1), arg(i + 2)), loc);
  }
}

void Compiler::emitJump(Op op, Reg condition, Label& target, Loc loc) {
  int jump = emit(op == Op::JUMP ? Instr::jump(0) : Instr::abx(op, condition, 0), loc);
  if (target.position >= 0) {
    patch(jump, target.position);
  } else {
    target.jumps.push_back(jump);
  }
}

void Compiler::bind(Label& label) {
  label.position = static_cast<int>(fn_->proto->code.size());
  for (int jump : label.jumps) patch(jump, label.position);
}

void Compiler::patch(int jump, int target) {
  Instr& instr = fn_->proto->code[jump];
  int distance = target - (jump + 1);
  int limit = instr.op() == Op::JUMP ? 1 << 23 : 1 << 15;
  if (distance >= limit || distance < -limit) {
    throw CompileError(Code::ProgramTooLarge, fn_->loc,
                       "this function is too long for its jumps");
  }
  instr = instr.withDistance(distance);
}

// --- Registers, constants and names ---

// Registers are recycled only among the same kind (reference or not, temporary
// or not). The garbage collector and the peephole pass depend on that.
Reg Compiler::take(bool isRef, bool isTemporary) {
  FunctionState& fn = *fn_;
  auto& free = fn.freeRegisters[isRef][isTemporary];
  Reg reg;
  if (!free.empty()) {
    reg = free.back();
    free.pop_back();
  } else {
    if (fn.proto->registerCount == kNoReg) {
      throw CompileError(Code::TooManyRegisters, fn.loc,
                         "this function needs more than 255 registers",
                         "split it into smaller functions");
    }
    reg = static_cast<Reg>(fn.proto->registerCount++);
    fn.isRef.push_back(isRef);
    fn.proto->isTemporary.push_back(isTemporary);
  }
  (isTemporary ? fn.temporaries : fn.variables).push_back(reg);
  return reg;
}

Compiler::RegisterScope::~RegisterScope() {
  while (inUse_.size() > mark_) {
    Reg reg = inUse_.back();
    inUse_.pop_back();
    fn_.freeRegisters[fn_.isRef[reg]][fn_.proto->isTemporary[reg]].push_back(reg);
  }
}

void Compiler::loadConstant(Reg dst, Value value, const Type* type, Loc loc) {
  Proto& proto = *fn_->proto;
  size_t index = 0;
  while (index < proto.constants.size() && (proto.constants[index].bits() != value.bits() ||
                                            proto.constantTypes[index] != type)) {
    ++index;
  }
  if (index == proto.constants.size()) {
    if (index > 0xffff) {
      throw CompileError(Code::ProgramTooLarge, loc, "too many constants in this function");
    }
    proto.constants.push_back(value);
    proto.constantTypes.push_back(type);
  }
  emit(Instr::abx(Op::LOAD_CONST, dst, static_cast<int>(index)), loc);
}

int Compiler::typeIndex(const Type* type, int limit, Loc loc) {
  size_t index = 0;
  while (index < program_.types.size() && program_.types[index] != type) ++index;
  if (index == program_.types.size()) program_.types.push_back(type);
  if (static_cast<int>(index) >= limit) {
    throw CompileError(Code::ProgramTooLarge, loc,
                       "this program prints or creates too many different types");
  }
  return static_cast<int>(index);
}

bool Compiler::livesInRegister(const Symbol& symbol) const {
  return symbol.depth == fn_->depth && !symbol.global && !symbol.needsCell() &&
         !symbol.isTopLevelFunction();
}

// Finds or adds a captured variable. If it belongs to a function further out,
// every function in between captures it too and passes it along.
Reg Compiler::captureIndex(FunctionState& fn, const Symbol& symbol) {
  if (auto found = fn.captureIndex.find(&symbol); found != fn.captureIndex.end()) {
    return found->second;
  }
  bool fromRegister = symbol.depth == fn.parent->depth;
  Reg from = fromRegister ? static_cast<Reg>(symbol.slot) : captureIndex(*fn.parent, symbol);
  auto& captures = fn.proto->captures;
  if (captures.size() == 255) {
    throw CompileError(Code::ProgramTooLarge, fn.loc,
                       "this function captures more than 255 variables");
  }
  Reg index = static_cast<Reg>(captures.size());
  captures.push_back({fromRegister, from, symbol.needsCell() || symbol.type->isRef()});
  return fn.captureIndex[&symbol] = index;
}

Reg Compiler::cellOf(const Symbol& symbol, Loc loc) {
  if (symbol.depth == fn_->depth) return static_cast<Reg>(symbol.slot);
  Reg cell = take(true, true);
  emit(Instr::abc(Op::GET_CAPTURE, cell, captureIndex(*fn_, symbol)), loc);
  return cell;
}

// --- Statements ---

void Compiler::block(const Block& stmts) {
  RegisterScope variables(*fn_, fn_->variables);
  statements(stmts);
}

void Compiler::statements(const Block& stmts) {
  for (const auto& stmt : stmts) {
    RegisterScope temporaries(*fn_, fn_->temporaries);
    std::visit([&](const auto& node) { compile(node, stmt->loc); }, stmt->node);
  }
}

void Compiler::compile(const LetStmt& n, Loc loc) {
  Symbol& symbol = *n.symbol;
  if (symbol.global) {
    emit(Instr::abx(Op::INIT_GLOBAL, value(*n.init), symbol.slot), loc);
  } else if (symbol.needsCell()) {
    Reg initial = value(*n.init);
    symbol.slot = take(true, false);
    emit(Instr::abc(Op::NEW_CELL, symbol.slot, initial, symbol.type->isRef()), loc);
  } else {
    symbol.slot = takeVariable(symbol.type);
    valueInto(*n.init, static_cast<Reg>(symbol.slot));
  }
}

void Compiler::compile(const AssignStmt& n, Loc loc) {
  if (const auto* name = std::get_if<Name>(&n.target->node)) {
    const Symbol& symbol = *name->symbol;
    // Always through a temporary: in `x = [1, x[0]]` writing x too early would
    // destroy the old value. The peephole pass removes the MOVE when it can.
    Reg source = value(*n.value);
    if (symbol.global) {
      emit(Instr::abx(Op::SET_GLOBAL, source, symbol.slot), loc);
    } else if (symbol.needsCell()) {
      emit(Instr::abc(Op::SET_CELL, cellOf(symbol, loc), source), loc);
    } else {
      emit(Instr::abc(Op::MOVE, symbol.slot, source), loc);
    }
  } else if (const auto* index = std::get_if<Index>(&n.target->node)) {
    Reg array = value(*index->object);
    Reg position = value(*index->index);
    Reg source = assignedValue(n, Instr::abc(Op::GET_INDEX, 0, array, position));
    emit(Instr::abc(Op::SET_INDEX, array, position, source), n.target->loc);
  } else {
    const auto& field = std::get<Field>(n.target->node);
    Reg object = value(*field.object);
    Reg source = assignedValue(n, Instr::abc(Op::GET_FIELD, 0, object, field.slot));
    emit(Instr::abc(Op::SET_FIELD, object, field.slot, source), n.target->loc);
  }
}

// The new value for an item or a field. `x.f += e` reads the old value with
// `load` before it evaluates `e`.
Reg Compiler::assignedValue(const AssignStmt& n, Instr load) {
  if (!n.compound) return value(*n.value);
  const Type* type = n.target->type;
  Reg old = takeTemporary(type);
  emit(Instr::abc(load.op(), old, load.b(), load.c()), n.target->loc);
  Reg amount = value(*n.value);
  Reg result = takeTemporary(type);
  emit(Instr::abc(arithmeticOp(n.compound->op, type), result, old, amount), n.compound->loc);
  return result;
}

void Compiler::compile(const ExprStmt& n, Loc loc, bool echo) {
  Reg result = value(*n.expr);
  if (echo && !n.expr->type->is(Kind::Void)) print(result, n.expr->type, '\n', loc);
}

void Compiler::compile(const IfStmt& n, Loc loc) {
  Label otherwise, end;
  jumpIf(*n.condition, false, otherwise);
  block(n.thenBlock);
  if (!n.elseBlock.empty()) emitJump(Op::JUMP, 0, end, loc);
  bind(otherwise);
  block(n.elseBlock);
  bind(end);
}

// The test sits below the body, so each round costs one jump and not two.
void Compiler::compile(const WhileStmt& n, Loc loc) {
  Label top, test, end;
  emitJump(Op::JUMP, 0, test, loc);
  bind(top);
  loopBody(n.body, end, test);
  bind(test);
  jumpIf(*n.condition, true, top);
  bind(end);
}

void Compiler::loopBody(const Block& body, Label& breakTarget, Label& continueTarget) {
  fn_->loops.push_back({breakTarget, continueTarget});
  block(body);
  fn_->loops.pop_back();
}

void Compiler::compile(const BreakStmt&, Loc loc) {
  emitJump(Op::JUMP, 0, fn_->loops.back().breakTarget, loc);
}

void Compiler::compile(const ContinueStmt&, Loc loc) {
  emitJump(Op::JUMP, 0, fn_->loops.back().continueTarget, loc);
}

void Compiler::compile(const ForStmt& n, Loc loc) {
  RegisterScope variables(*fn_, fn_->variables);
  Reg i = takeVariable(types_.intType);
  Reg limit = takeVariable(types_.intType);
  valueInto(*n.from, i);
  valueInto(*n.to, limit);
  n.symbol->slot = i;

  Label top, next, end;
  Reg enter = takeTemporary(types_.boolType);
  emit(Instr::abc(Op::LT_I, enter, i, limit), loc);
  emitJump(Op::JUMP_IF_FALSE, enter, end, loc);
  bind(top);
  loopBody(n.body, end, next);
  bind(next);
  emit(Instr::abc(Op::FOR_LOOP, i, limit), loc);
  emitJump(Op::JUMP, 0, top, loc);
  bind(end);
}

void Compiler::compile(const ReturnStmt& n, Loc loc) {
  emit(n.value ? Instr::abc(Op::RETURN, value(*n.value)) : Instr::abc(Op::RETURN_VOID), loc);
}

void Compiler::compile(const BlockStmt& n, Loc) { block(n.body); }

void Compiler::compile(const FnStmt& n, Loc loc) {
  if (n.symbol->isTopLevelFunction()) {
    functionBody(n.symbol->slot, *n.function);
    return;
  }
  // The register is assigned first so that the body can capture the function
  // itself. CLOSURE stores the closure before it copies the captures.
  n.symbol->slot = takeVariable(n.symbol->type);
  closure(*n.function, static_cast<Reg>(n.symbol->slot), loc);
}

// --- Expressions ---

Reg Compiler::value(const Expr& e) {
  const auto* name = std::get_if<Name>(&e.node);
  if (name && livesInRegister(*name->symbol)) return static_cast<Reg>(name->symbol->slot);
  Reg dst = takeTemporary(e.type);
  valueInto(e, dst);
  return dst;
}

void Compiler::valueInto(const Expr& e, Reg dst) {
  RegisterScope temporaries(*fn_, fn_->temporaries);
  std::visit([&](const auto& node) { compile(node, e, dst); }, e.node);
}

// Jumps to `target` if the bool `e` equals `when`. Conditions made of !, && and
// || turn into control flow directly, without storing a bool anywhere.
void Compiler::jumpIf(const Expr& e, bool when, Label& target) {
  RegisterScope temporaries(*fn_, fn_->temporaries);
  if (const auto* unary = std::get_if<Unary>(&e.node)) {
    return jumpIf(*unary->operand, !when, target);  // the only unary bool operator is !
  }
  const auto* binary = std::get_if<Binary>(&e.node);
  if (binary && (binary->op == BinaryOp::And || binary->op == BinaryOp::Or)) {
    bool decisive = binary->op == BinaryOp::Or;  // the left value that settles the answer
    if (when == decisive) {
      jumpIf(*binary->left, when, target);
      jumpIf(*binary->right, when, target);
    } else {
      Label skip;
      jumpIf(*binary->left, decisive, skip);
      jumpIf(*binary->right, when, target);
      bind(skip);
    }
    return;
  }
  Reg condition;
  if (binary && binary->op == BinaryOp::Ne) {
    // There is no "not equal" instruction: test for equal and flip the jump.
    condition = takeTemporary(types_.boolType);
    Reg left = value(*binary->left);
    Reg right = value(*binary->right);
    emit(Instr::abc(arithmeticOp(BinaryOp::Eq, binary->left->type), condition, left, right), e.loc);
    when = !when;
  } else {
    condition = value(e);
  }
  emitJump(when ? Op::JUMP_IF_TRUE : Op::JUMP_IF_FALSE, condition, target, e.loc);
}

void Compiler::compile(const IntLit& n, const Expr& e, Reg dst) {
  if (n.value == static_cast<int16_t>(n.value)) {
    emit(Instr::abx(Op::LOAD_INT, dst, static_cast<int>(n.value)), e.loc);
  } else {
    loadConstant(dst, Value::ofInt(n.value), e.type, e.loc);
  }
}

void Compiler::compile(const FloatLit& n, const Expr& e, Reg dst) {
  loadConstant(dst, Value::ofFloat(n.value), e.type, e.loc);
}

void Compiler::compile(const BoolLit& n, const Expr& e, Reg dst) {
  emit(Instr::abx(Op::LOAD_INT, dst, n.value), e.loc);
}

void Compiler::compile(const StringLit& n, const Expr& e, Reg dst) {
  StringObject*& constant = strings_[n.value];
  if (!constant) {
    const std::string& text = program_.texts.emplace_back(n.value);
    constant = &program_.strings.emplace_back(StringObject::constant(text));
  }
  loadConstant(dst, Value::ofRef(constant), e.type, e.loc);
}

void Compiler::compile(const NilLit&, const Expr& e, Reg dst) {
  emit(Instr::abx(Op::LOAD_INT, dst, 0), e.loc);
}

void Compiler::compile(const Name& n, const Expr& e, Reg dst) {
  const Symbol& symbol = *n.symbol;
  if (symbol.isTopLevelFunction()) {
    emit(Instr::abx(Op::CLOSURE, dst, symbol.slot), e.loc);
  } else if (symbol.global) {
    emit(Instr::abx(Op::GET_GLOBAL, dst, symbol.slot), e.loc);
  } else if (symbol.needsCell()) {
    emit(Instr::abc(Op::GET_CELL, dst, cellOf(symbol, e.loc)), e.loc);
  } else if (symbol.depth == fn_->depth) {
    emit(Instr::abc(Op::MOVE, dst, symbol.slot), e.loc);
  } else {
    emit(Instr::abc(Op::GET_CAPTURE, dst, captureIndex(*fn_, symbol)), e.loc);
  }
}

void Compiler::compile(const Unary& n, const Expr& e, Reg dst) {
  Op op = n.op == UnaryOp::Not ? Op::NOT : e.type->is(Kind::Float) ? Op::NEG_F : Op::NEG_I;
  emit(Instr::abc(op, dst, value(*n.operand)), e.loc);
}

void Compiler::compile(const Binary& n, const Expr& e, Reg dst) {
  if (n.op == BinaryOp::And || n.op == BinaryOp::Or) {
    Label isFalse, end;
    jumpIf(e, false, isFalse);
    emit(Instr::abx(Op::LOAD_INT, dst, 1), e.loc);
    emitJump(Op::JUMP, 0, end, e.loc);
    bind(isFalse);
    emit(Instr::abx(Op::LOAD_INT, dst, 0), e.loc);
    bind(end);
    return;
  }
  Reg left = value(*n.left);
  Reg right = value(*n.right);
  // a > b is b < a, and a >= b is b <= a.
  if (n.op == BinaryOp::Gt || n.op == BinaryOp::Ge) std::swap(left, right);
  emit(Instr::abc(arithmeticOp(n.op, n.left->type), dst, left, right), e.loc);
  if (n.op == BinaryOp::Ne) emit(Instr::abc(Op::NOT, dst, dst), e.loc);
}

void Compiler::compile(const Call& n, const Expr& e, Reg dst) {
  if (n.target == Call::Target::Builtin) return builtinCall(n, e, dst);
  Reg callee = n.target == Call::Target::Value ? value(*n.callee) : kNoReg;
  std::vector<Reg> args;
  for (const auto& arg : n.args) args.push_back(value(*arg));
  if (n.target == Call::Target::Value) {
    emit(Instr::abc(Op::CALL, dst, callee), e.loc);
  } else if (n.target == Call::Target::TopLevelFunction) {
    emit(Instr::abx(Op::CALL_FN, dst, std::get<Name>(n.callee->node).symbol->slot), e.loc);
  } else {
    emit(Instr::abx(Op::NEW_STRUCT, dst, typeIndex(e.type, 1 << 16, e.loc)), e.loc);
  }
  emitArgs(args, e.loc);
}

void Compiler::builtinCall(const Call& n, const Expr& e, Reg dst) {
  std::vector<Reg> args;
  for (const auto& arg : n.args) args.push_back(value(*arg));
  const Type* first = n.args.empty() ? nullptr : n.args[0]->type;
  switch (n.builtin) {
    case Builtin::Print:
      for (size_t i = 0; i < args.size(); ++i) {
        print(args[i], n.args[i]->type, i + 1 == args.size() ? '\n' : ' ', e.loc);
      }
      break;
    case Builtin::Len:
      emit(Instr::abc(first->is(Kind::Array) ? Op::LEN_ARRAY : Op::LEN_STRING, dst, args[0]),
           e.loc);
      break;
    case Builtin::Push: emit(Instr::abc(Op::PUSH, args[0], args[1]), e.loc); break;
    case Builtin::Pop: emit(Instr::abc(Op::POP, dst, args[0]), e.loc); break;
    case Builtin::Str:
      emit(Instr::abc(Op::TO_STRING, dst, args[0], typeIndex(first, 256, e.loc)), e.loc);
      break;
    case Builtin::Int: emit(Instr::abc(Op::FLOAT_TO_INT, dst, args[0]), e.loc); break;
    case Builtin::Float: emit(Instr::abc(Op::INT_TO_FLOAT, dst, args[0]), e.loc); break;
    case Builtin::Sqrt: emit(Instr::abc(Op::SQRT, dst, args[0]), e.loc); break;
    case Builtin::Clock: emit(Instr::abc(Op::CLOCK, dst), e.loc); break;
  }
}

void Compiler::print(Reg value, const Type* type, char end, Loc loc) {
  emit(Instr::abc(Op::PRINT, value, typeIndex(type, 256, loc), end), loc);
}

void Compiler::compile(const Index& n, const Expr& e, Reg dst) {
  Reg object = value(*n.object);
  Reg index = value(*n.index);
  Op op = n.object->type->is(Kind::Array) ? Op::GET_INDEX : Op::CHAR_AT;
  emit(Instr::abc(op, dst, object, index), e.loc);
}

void Compiler::compile(const Field& n, const Expr& e, Reg dst) {
  emit(Instr::abc(Op::GET_FIELD, dst, value(*n.object), n.slot), e.loc);
}

void Compiler::compile(const ArrayLit& n, const Expr& e, Reg dst) {
  emit(Instr::abc(Op::NEW_ARRAY, dst, e.type->element->isRef()), e.loc);
  for (const auto& item : n.items) {
    RegisterScope temporaries(*fn_, fn_->temporaries);
    emit(Instr::abc(Op::PUSH, dst, value(*item)), item->loc);
  }
}

void Compiler::compile(const ArrayFill& n, const Expr& e, Reg dst) {
  Reg item = value(*n.value);
  Reg count = value(*n.count);
  emit(Instr::abc(Op::NEW_ARRAY, dst, e.type->element->isRef()), e.loc);
  emit(Instr::abc(Op::FILL, dst, item, count), e.loc);
}

void Compiler::compile(const Lambda& n, const Expr& e, Reg dst) {
  closure(*n.function, dst, e.loc);
}

}  // namespace loonie
