// Functions, registers, constants and jumps.
#include "compile/compiler.h"

#include <format>

#include "diagnostics.h"
#include "peephole.h"

namespace loonie {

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
  fn.proto->closureShape = {static_cast<int64_t>(fn.proto->captures.size()),
                            fn.proto->captureIsRef.data()};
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
  captures.push_back({fromRegister, from});
  fn.proto->captureIsRef.push_back(symbol.needsCell() || symbol.type->isRef());
  return fn.captureIndex[&symbol] = index;
}

Reg Compiler::cellOf(const Symbol& symbol, Loc loc) {
  if (symbol.depth == fn_->depth) return static_cast<Reg>(symbol.slot);
  Reg cell = take(true, true);
  emit(Instr::abc(Op::GET_CAPTURE, cell, captureIndex(*fn_, symbol)), loc);
  return cell;
}

}  // namespace loonie
