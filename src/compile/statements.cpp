#include "compile/compiler.h"

namespace loonie {

using Kind = Type::Kind;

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

}  // namespace loonie
