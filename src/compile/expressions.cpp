#include <cmath>
#include <limits>
#include <utility>

#include "compile/compiler.h"

namespace loonie {

using Kind = Type::Kind;

Op Compiler::arithmeticOp(BinaryOp op, const Type* type) {
  bool isFloat = type->is(Kind::Float);
  switch (op) {
    case BinaryOp::Add:
      return type->is(Kind::String) ? Op::CONCAT : isFloat ? Op::ADD_F : Op::ADD_I;
    case BinaryOp::Sub: return isFloat ? Op::SUB_F : Op::SUB_I;
    case BinaryOp::Mul: return isFloat ? Op::MUL_F : Op::MUL_I;
    case BinaryOp::Div: return isFloat ? Op::DIV_F : Op::DIV_I;
    case BinaryOp::Mod: return Op::MOD_I;
    case BinaryOp::BitAnd: return Op::AND_I;
    case BinaryOp::BitOr: return Op::OR_I;
    case BinaryOp::BitXor: return Op::XOR_I;
    case BinaryOp::ShiftLeft: return Op::SHL_I;
    case BinaryOp::ShiftRight: return Op::SHR_I;
    case BinaryOp::ShiftRightZero: return Op::USHR_I;
    case BinaryOp::Lt:
    case BinaryOp::Gt: return isFloat ? Op::LT_F : Op::LT_I;
    case BinaryOp::Le:
    case BinaryOp::Ge: return isFloat ? Op::LE_F : Op::LE_I;
    default: return type->is(Kind::String) ? Op::EQ_S : isFloat ? Op::EQ_F : Op::EQ_I;
  }
}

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
  // There are many NaNs, and which one 0.0 / 0.0 gives depends on the processor. Programs
  // cannot tell them apart, so one is enough.
  double value = std::isnan(n.value) ? std::numeric_limits<double>::quiet_NaN() : n.value;
  loadConstant(dst, Value::ofFloat(value), e.type, e.loc);
}

void Compiler::compile(const BoolLit& n, const Expr& e, Reg dst) {
  emit(Instr::abx(Op::LOAD_INT, dst, n.value), e.loc);
}

void Compiler::compile(const StringLit& n, const Expr& e, Reg dst) {
  auto [constant, isNew] = strings_.try_emplace(n.value);
  if (isNew) constant->second = program_.addString(n.value);
  loadConstant(dst, constant->second, e.type, e.loc);
}

void Compiler::compile(const EnumLit& n, const Expr& e, Reg dst) {
  if (e.type->form != EnumForm::Object) {
    if (n.args.empty()) {
      bool isNull = e.type->form == EnumForm::Nullable;
      emit(Instr::abx(Op::LOAD_INT, dst, isNull ? 0 : n.variant), e.loc);
    } else {
      valueInto(*n.args[0], dst);
    }
    return;
  }
  const Type* layout = e.type->variants[n.variant].layout;
  if (n.args.empty()) {
    auto [constant, isNew] = emptyVariants_.try_emplace(layout);
    if (isNew) constant->second = program_.addEmptyVariant(layout, n.variant);
    return loadConstant(dst, constant->second, e.type, e.loc);
  }
  std::vector<Reg> fields{takeTemporary(types_.intType)};
  emit(Instr::abx(Op::LOAD_INT, fields[0], n.variant), e.loc);
  for (const auto& arg : n.args) fields.push_back(value(*arg));
  emit(Instr::abx(Op::NEW_STRUCT, dst, typeIndex(layout, 1 << 16, e.loc)), e.loc);
  emitArgs(fields, e.loc);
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
  } else if (n.target == Call::Target::Library) {
    emit(Instr::abc(Op::CALL_LIBRARY, dst, n.library, args.size()), e.loc);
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
      emit(first->is(Kind::Char)
               ? Instr::abc(Op::CHAR_TO_STRING, dst, args[0])
               : Instr::abc(Op::TO_STRING, dst, args[0], typeIndex(first, 256, e.loc)),
           e.loc);
      break;
    case Builtin::Int: emit(Instr::abc(Op::FLOAT_TO_INT, dst, args[0]), e.loc); break;
    case Builtin::Float: emit(Instr::abc(Op::INT_TO_FLOAT, dst, args[0]), e.loc); break;
    case Builtin::Char: emit(Instr::abc(Op::INT_TO_CHAR, dst, args[0]), e.loc); break;
    case Builtin::Sqrt: emit(Instr::abc(Op::SQRT, dst, args[0]), e.loc); break;
    case Builtin::Clock: emit(Instr::abc(Op::CLOCK, dst), e.loc); break;
    case Builtin::Slice: slice(first, std::move(args), dst, e.loc); break;
  }
}

// `args` are the whole, the start and maybe the end.
void Compiler::slice(const Type* type, std::vector<Reg> args, Reg dst, Loc loc) {
  bool isArray = type->is(Kind::Array);
  if (args.size() == 2) {
    args.push_back(takeTemporary(types_.intType));
    emit(Instr::abc(isArray ? Op::LEN_ARRAY : Op::LEN_STRING, args[2], args[0]), loc);
  }
  emit(Instr::abc(isArray ? Op::SLICE_ARRAY : Op::SLICE_STRING, dst, args[0], args[1]), loc);
  emitArgs({args[2]}, loc);
}

void Compiler::print(Reg value, const Type* type, char end, Loc loc) {
  emit(Instr::abc(Op::PRINT, value, typeIndex(type, 256, loc), end), loc);
}

void Compiler::compile(const Index& n, const Expr& e, Reg dst) {
  Reg object = value(*n.object);
  Reg index = value(*n.index);
  Op op = Op::CHAR_AT;
  if (n.object->type->is(Kind::Array)) {
    // Not the type of `e`: a char that int() has turned into a number is an int there.
    bool isByte = n.object->type->element->itemKind() == ItemKind::Byte;
    op = isByte ? Op::GET_INDEX_BYTE : Op::GET_INDEX;
  }
  emit(Instr::abc(op, dst, object, index), e.loc);
}

void Compiler::compile(const Field& n, const Expr& e, Reg dst) {
  emit(Instr::abc(Op::GET_FIELD, dst, value(*n.object), n.slot), e.loc);
}

void Compiler::compile(const ArrayLit& n, const Expr& e, Reg dst) {
  emit(Instr::abc(Op::NEW_ARRAY, dst, static_cast<int>(e.type->element->itemKind())), e.loc);
  for (const auto& item : n.items) {
    RegisterScope temporaries(*fn_, fn_->temporaries);
    emit(Instr::abc(Op::PUSH, dst, value(*item)), item->loc);
  }
}

void Compiler::compile(const ArrayFill& n, const Expr& e, Reg dst) {
  Reg item = value(*n.value);
  Reg count = value(*n.count);
  emit(Instr::abc(Op::NEW_ARRAY, dst, static_cast<int>(e.type->element->itemKind())), e.loc);
  emit(Instr::abc(Op::FILL, dst, item, count), e.loc);
}

void Compiler::compile(const Lambda& n, const Expr& e, Reg dst) {
  closure(*n.function, dst, e.loc);
}

void Compiler::compile(const BlockExpr& n, const Expr&, Reg dst) {
  RegisterScope variables(*fn_, fn_->variables);
  statements(n.stmts);
  if (n.value) valueInto(*n.value, dst);
}

}  // namespace loonie
