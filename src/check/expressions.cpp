#include <format>
#include <set>

#include "check/checker.h"
#include "check/suggest.h"

namespace loonie {
namespace {

using Kind = Type::Kind;

std::string conversionHelp(const Type* want, const Type* got) {
  if (want->is(Kind::Float) && got->is(Kind::Int)) return "use float(...) to convert an int";
  if (want->is(Kind::Int) && got->is(Kind::Float)) {
    return "use int(...) to convert a float, which drops the fraction";
  }
  if (want->is(Kind::String)) return "use str(...) to turn a value into a string";
  return "";
}

bool supports(BinaryOp op, const Type* type) {
  switch (op) {
    case BinaryOp::Add: return type->isNumber() || type->is(Kind::String);
    case BinaryOp::Mod: return type->is(Kind::Int);
    case BinaryOp::Eq:
    case BinaryOp::Ne: return !type->is(Kind::Array) && !type->is(Kind::Function);
    default: return type->isNumber();
  }
}

}  // namespace

ExprPtr Checker::fail(const syntax::Expr& e, Diagnostic diagnostic) {
  error(std::move(diagnostic));
  return makeExpr(e, types_.errorType, NilLit{});
}

ExprPtr Checker::inferAllowVoid(const syntax::Expr& e, const Type* expected) {
  return std::visit([&](const auto& node) { return infer(node, e, expected); }, e.node);
}

ExprPtr Checker::infer(const syntax::Expr& e, const Type* expected) {
  ExprPtr result = inferAllowVoid(e, expected);
  if (result->type->is(Kind::Void)) {
    return fail(e, {Code::NoValue, e.loc, "this call does not return a value"});
  }
  return result;
}

ExprPtr Checker::expect(const syntax::Expr& e, const Type* want, const std::string& what) {
  ExprPtr result = infer(e, want);
  if (!fits(result->type, want)) {
    error({Code::WrongType, e.loc,
           std::format("{} must be {}, but this is {}", what, want->name, result->type->name),
           conversionHelp(want, result->type)});
  }
  return result;
}

ExprPtr Checker::infer(const syntax::IntLit& n, const syntax::Expr& e, const Type*) {
  return makeExpr(e, types_.intType, IntLit{n.value});
}

ExprPtr Checker::infer(const syntax::FloatLit& n, const syntax::Expr& e, const Type*) {
  return makeExpr(e, types_.floatType, FloatLit{n.value});
}

ExprPtr Checker::infer(const syntax::BoolLit& n, const syntax::Expr& e, const Type*) {
  return makeExpr(e, types_.boolType, BoolLit{n.value});
}

ExprPtr Checker::infer(const syntax::StringLit& n, const syntax::Expr& e, const Type*) {
  return makeExpr(e, types_.stringType, StringLit{n.value});
}

ExprPtr Checker::infer(const syntax::NilLit&, const syntax::Expr& e, const Type* expected) {
  if (!expected) {
    return fail(e, {Code::UnclearType, e.loc, "cannot tell which struct this nil stands for",
                    "write the type, as in let node: Node = nil;"});
  }
  if (!expected->is(Kind::Struct) && !expected->hasError) {
    return fail(e, {Code::UnexpectedNil, e.loc,
                    std::format("only structs can be nil, but {} is expected here",
                                expected->name)});
  }
  return makeExpr(e, expected, NilLit{});
}

ExprPtr Checker::infer(const syntax::Name& n, const syntax::Expr& e, const Type*) {
  Symbol* symbol = lookup(n.name);
  if (!symbol) return undefined(e, n.name);
  return makeExpr(e, symbol->type, Name{symbol});
}

ExprPtr Checker::infer(const syntax::Unary& n, const syntax::Expr& e, const Type*) {
  if (n.op == UnaryOp::Not) {
    ExprPtr operand = expect(*n.operand, types_.boolType, "the operand of '!'");
    return makeExpr(e, types_.boolType, Unary{n.op, std::move(operand)});
  }
  ExprPtr operand = infer(*n.operand);
  const Type* type = operand->type;
  if (!type->isNumber() && !type->hasError) {
    return fail(e, {Code::OperatorType, e.loc,
                    std::format("operator '-' does not work on {}", type->name)});
  }
  return makeExpr(e, type, Unary{n.op, std::move(operand)});
}

ExprPtr Checker::infer(const syntax::Binary& n, const syntax::Expr& e, const Type*) {
  ExprPtr left, right;
  if (n.op == BinaryOp::And || n.op == BinaryOp::Or) {
    std::string what = std::format("each side of '{}'", spelling(n.op));
    left = expect(*n.left, types_.boolType, what);
    right = expect(*n.right, types_.boolType, what);
    return makeExpr(e, types_.boolType, Binary{n.op, std::move(left), std::move(right)});
  }
  if (std::holds_alternative<syntax::NilLit>(n.left->node)) {
    // In `nil == x` the right side has to be typed first.
    right = infer(*n.right);
    left = infer(*n.left, right->type);
  } else {
    left = infer(*n.left);
    right = infer(*n.right, left->type);
  }
  const Type* type = binaryType(n.op, left->type, right->type, e.loc);
  return makeExpr(e, type, Binary{n.op, std::move(left), std::move(right)});
}

// The type of `left op right`. Reports an error if the operator does not allow
// them.
const Type* Checker::binaryType(BinaryOp op, const Type* left, const Type* right, Loc loc) {
  const Type* failed = isComparison(op) ? types_.boolType : types_.errorType;
  if (left->hasError || right->hasError) return failed;
  if (left != right) {
    bool mixed = left->isNumber() && right->isNumber();
    error({Code::OperatorType, loc,
           std::format("operator '{}' cannot combine {} and {}", spelling(op), left->name,
                       right->name),
           mixed ? "there are no implicit conversions: use float(...) or int(...)" : ""});
    return failed;
  }
  if (!supports(op, left)) {
    error({Code::OperatorType, loc,
           std::format("operator '{}' does not work on {}", spelling(op), left->name)});
    return failed;
  }
  return isComparison(op) ? types_.boolType : left;
}

ExprPtr Checker::infer(const syntax::Index& n, const syntax::Expr& e, const Type*) {
  ExprPtr object = infer(*n.object);
  ExprPtr index = expect(*n.index, types_.intType, "the index");
  const Type* type = object->type;
  if (type->is(Kind::Array)) {
    type = type->element;
  } else if (!type->is(Kind::String) && !type->hasError) {
    return fail(e, {Code::NotIndexable, object->loc,
                    std::format("cannot index into {}", type->name)});
  }
  return makeExpr(e, type, Index{std::move(object), std::move(index)});
}

ExprPtr Checker::infer(const syntax::Field& n, const syntax::Expr& e, const Type*) {
  ExprPtr object = infer(*n.object);
  const Type* type = object->type;
  if (type->hasError) return makeExpr(e, types_.errorType, NilLit{});
  if (!type->is(Kind::Struct)) {
    return fail(e, {Code::UnknownField, e.loc, std::format("{} has no fields", type->name)});
  }
  std::set<std::string> known;
  for (size_t i = 0; i < type->fields.size(); ++i) {
    const FieldInfo& field = type->fields[i];
    if (field.name == n.name.text) {
      return makeExpr(e, field.type, Field{std::move(object), field.name, static_cast<int>(i)});
    }
    known.insert(field.name);
  }
  return fail(e, {Code::UnknownField, e.loc,
                  std::format("struct '{}' has no field '{}'", type->name, n.name.text),
                  suggest(n.name.text, known)});
}

ExprPtr Checker::infer(const syntax::ArrayLit& n, const syntax::Expr& e, const Type* expected) {
  ArrayLit array;
  const Type* element = nullptr;
  if (expected && expected->is(Kind::Array)) element = expected->element;
  if (expected && expected->is(Kind::Error)) element = types_.errorType;
  if (!element && n.items.empty()) {
    return fail(e, {Code::UnclearType, e.loc, "cannot tell the element type of this empty array",
                    "write the type, as in let items: [int] = [];"});
  }
  for (const auto& item : n.items) {
    array.items.push_back(element ? expect(*item, element, "every array item") : infer(*item));
    if (!element) element = array.items[0]->type;
  }
  return makeExpr(e, types_.array(element), std::move(array));
}

ExprPtr Checker::infer(const syntax::ArrayFill& n, const syntax::Expr& e, const Type* expected) {
  const Type* hint = expected && expected->is(Kind::Array) ? expected->element : nullptr;
  ExprPtr value = infer(*n.value, hint);
  ExprPtr count = expect(*n.count, types_.intType, "the array length");
  const Type* type = types_.array(value->type);
  return makeExpr(e, type, ArrayFill{std::move(value), std::move(count)});
}

ExprPtr Checker::infer(const syntax::Lambda& n, const syntax::Expr& e, const Type*) {
  const Type* type = signature(*n.function);
  return makeExpr(e, type, Lambda{function(*n.function, type)});
}

}  // namespace loonie
