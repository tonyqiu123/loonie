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
    Reg initial = n.init ? value(*n.init) : takeTemporary(symbol.type);
    if (!n.init) emit(Instr::abx(Op::LOAD_INT, initial, 0), loc);
    emit(Instr::abx(Op::INIT_GLOBAL, initial, symbol.slot), loc);
    return;
  }
  if (n.init && canShareRegister(symbol, *n.init)) {
    symbol.slot = std::get<Name>(n.init->node).symbol->slot;
    return;
  }
  newVariable(symbol, loc, [&](Reg dst) {
    if (n.init) {
      valueInto(*n.init, dst);
    } else if (symbol.needsCell()) {
      emit(Instr::abx(Op::LOAD_INT, dst, 0), loc);
    }
  });
}

// Whether `symbol` can live in the register of the variable that it gets its value from,
// because neither of them changes any more.
bool Compiler::canShareRegister(const Symbol& symbol, const Expr& value) const {
  const auto* name = std::get_if<Name>(&value.node);
  return name && !symbol.assigned && !name->symbol->assigned && livesInRegister(*name->symbol);
}

// Finds a place for a local variable. `load` writes the first value into a register.
template <typename Load>
void Compiler::newVariable(Symbol& symbol, Loc loc, Load load) {
  if (symbol.needsCell()) {
    Reg initial = takeTemporary(symbol.type);
    load(initial);
    symbol.slot = take(true, false);
    emit(Instr::abc(Op::NEW_CELL, symbol.slot, initial, symbol.type->isRef()), loc);
  } else {
    symbol.slot = takeVariable(symbol.type);
    load(static_cast<Reg>(symbol.slot));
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
    bool isByte = index->object->type->element->itemKind() == ItemKind::Byte;
    Op get = isByte ? Op::GET_INDEX_BYTE : Op::GET_INDEX;
    Op set = isByte ? Op::SET_INDEX_BYTE : Op::SET_INDEX;
    Reg source = assignedValue(n, Instr::abc(get, 0, array, position));
    emit(Instr::abc(set, array, position, source), n.target->loc);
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

void Compiler::compile(const MatchStmt& n, Loc loc) {
  RegisterScope variables(*fn_, fn_->variables);
  const auto* name = std::get_if<Name>(&n.subject->node);
  bool isFixed = !name || !name->symbol->assigned;  // while the match runs
  std::vector<Label> labels(n.arms.size() + 1);     // the last one is for `otherwise`
  Reg subject;
  {
    // An arm can be the whole rest of a function, so these go back before it starts.
    RegisterScope temporaries(*fn_, fn_->temporaries);
    subject = value(*n.subject);
    // Never a temporary, because each payload value is read from it.
    if (fn_->proto->isTemporary[subject]) {
      Reg variable = takeVariable(n.subject->type);
      emit(Instr::abc(Op::MOVE, variable, subject), loc);
      subject = variable;
    }
    jumpToArm(n, subject, labels, loc);
  }

  bool isUnboxed = n.subject->type->form == EnumForm::Nullable;
  Label end;
  for (size_t i = 0; i < n.arms.size(); ++i) {
    const MatchStmt::Arm& arm = n.arms[i];
    RegisterScope payload(*fn_, fn_->variables);
    RegisterScope temporaries(*fn_, fn_->temporaries);
    bind(labels[i]);
    for (size_t field = 0; field < arm.payload.size(); ++field) {
      if (!arm.payload[field]) continue;
      Symbol& symbol = *arm.payload[field];
      if (isUnboxed && isFixed && !symbol.assigned) {
        symbol.slot = subject;
        continue;
      }
      newVariable(symbol, loc, [&](Reg dst) {
        emit(isUnboxed ? Instr::abc(Op::MOVE, dst, subject)
                       : Instr::abc(Op::GET_FIELD, dst, subject, static_cast<int>(field) + 1),
             loc);
      });
    }
    block(arm.body);
    emitJump(Op::JUMP, 0, end, loc);
  }
  bind(labels.back());
  block(n.otherwise);
  bind(end);
}

void Compiler::jumpToArm(const MatchStmt& n, Reg subject, std::vector<Label>& labels, Loc loc) {
  const Type& type = *n.subject->type;
  std::vector<size_t> armOf(type.variants.size(), n.arms.size());
  for (size_t i = 0; i < n.arms.size(); ++i) {
    for (int variant : n.arms[i].variants) armOf[variant] = i;
  }
  // The first arm comes right behind this, so only the other variant has to jump.
  auto chooseBetween = [&](Reg isSecond, size_t first, size_t second) {
    if (first == second) return;
    if (first == 0) {
      emitJump(Op::JUMP_IF_TRUE, isSecond, labels[second], loc);
    } else {
      emitJump(Op::JUMP_IF_FALSE, isSecond, labels[first], loc);
    }
  };
  if (type.form == EnumForm::Nullable) {
    size_t empty = type.variants[0].payload.empty() ? 0 : 1;
    chooseBetween(subject, armOf[empty], armOf[1 - empty]);
    return;
  }
  Reg number = subject;
  if (type.form == EnumForm::Object) {
    number = takeTemporary(types_.intType);
    emit(Instr::abc(Op::GET_FIELD, number, subject, 0), loc);
  }
  if (type.variants.size() == 2) {
    chooseBetween(number, armOf[0], armOf[1]);
  } else if (n.arms.size() == 1 && n.arms[0].variants.size() == 1) {
    Reg wanted = takeTemporary(types_.intType);
    Reg isEqual = takeTemporary(types_.boolType);
    emit(Instr::abx(Op::LOAD_INT, wanted, n.arms[0].variants[0]), loc);
    emit(Instr::abc(Op::EQ_I, isEqual, number, wanted), loc);
    emitJump(Op::JUMP_IF_FALSE, isEqual, labels.back(), loc);
  } else {
    emit(Instr::abc(Op::SWITCH, number, static_cast<int>(type.variants.size())), loc);
    for (size_t arm : armOf) emitJump(Op::JUMP, 0, labels[arm], loc);
  }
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

void Compiler::compile(const BlockStmt& n, Loc) {
  if (!n.hasExit) return block(n.body);
  Label end;
  fn_->exits.push_back(&end);
  block(n.body);
  fn_->exits.pop_back();
  bind(end);
}

void Compiler::compile(const LeaveStmt& n, Loc loc) {
  emitJump(Op::JUMP, 0, *fn_->exits[fn_->exits.size() - 1 - n.levels], loc);
}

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
