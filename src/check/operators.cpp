// Operators: the types they work on, and the methods behind a comparison.
#include <algorithm>
#include <format>
#include <utility>

#include "check/checker.h"

namespace loonie {
namespace {

using Kind = Type::Kind;

std::string mixedHelp(BinaryOp op, const Type* left, const Type* right) {
  if (left->isNumber() && right->isNumber()) {
    return "there are no implicit conversions: use float(...) or int(...)";
  }
  bool hasChar = left->is(Kind::Char) || right->is(Kind::Char);
  bool hasString = left->is(Kind::String) || right->is(Kind::String);
  if (!hasChar || !hasString) return "";
  return op == BinaryOp::Add ? "use str(...) to turn the char into a string"
                             : "'a' is a char and \"a\" is a string";
}

bool supports(BinaryOp op, const Type* type) {
  switch (op) {
    case BinaryOp::Add: return type->isNumber() || type->is(Kind::String);
    case BinaryOp::Sub:
    case BinaryOp::Mul:
    case BinaryOp::Div: return type->isNumber();
    case BinaryOp::Eq:
    case BinaryOp::Ne:
      if (type->is(Kind::Enum)) {
        return std::ranges::all_of(type->variants, &std::vector<const Type*>::empty,
                                   &Variant::payload);
      }
      return !type->is(Kind::Array) && !type->is(Kind::Function) && !type->is(Kind::Parameter) &&
             !type->isTuple();
    case BinaryOp::Lt:
    case BinaryOp::Le:
    case BinaryOp::Gt:
    case BinaryOp::Ge: return type->isNumber() || type->is(Kind::Char);
    default: return type->is(Kind::Int);
  }
}

bool isEquality(BinaryOp op) { return op == BinaryOp::Eq || op == BinaryOp::Ne; }

std::string missingMethodHelp(BinaryOp op, const Type* type) {
  if (!isComparison(op)) return type->is(Kind::Parameter) ? type->name + " can be any type" : "";
  std::string_view method = isEquality(op) ? "equals" : "compare";
  if (type->is(Kind::Parameter)) {
    return std::format("{0} can be any type; write <{0}: {1}> for those that have '{2}'",
                       type->name, isEquality(op) ? "Equal" : "Ordered", method);
  }
  if (type->is(Kind::Function)) return "";
  if (type->isTuple()) {
    return std::format("it works on 2 or 3 items that have a method '{}'", method);
  }
  return std::format("it works on types with a method '{}'", method);
}

}  // namespace

ExprPtr Checker::infer(const syntax::Unary& n, const syntax::Expr& e, const Type*) {
  if (n.op == UnaryOp::Not) {
    ExprPtr operand = expect(*n.operand, types_.boolType, "the operand of '!'");
    return makeExpr(e, types_.boolType, Unary{n.op, std::move(operand)});
  }
  ExprPtr operand = infer(*n.operand);
  const Type* type = operand->type;
  bool works = n.op == UnaryOp::Negate ? type->isNumber() : type->is(Kind::Int);
  if (!works && !type->hasError) {
    return fail(e, {Code::OperatorType, e.loc,
                    std::format("operator '{}' does not work on {}", spelling(n.op), type->name)});
  }
  if (n.op == UnaryOp::BitNot) {  // ~x is x ^ -1
    ExprPtr allOnes = makeExpr(e, type, IntLit{-1});
    return makeExpr(e, type, Binary{BinaryOp::BitXor, std::move(operand), std::move(allOnes)});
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
  // Nothing has a method, so comparing with nil always asks about the object itself.
  bool hasNil = std::holds_alternative<NilLit>(left->node) ||
                std::holds_alternative<NilLit>(right->node);
  int method = hasNil ? -1 : comparisonMethod(n.op, left->type);
  if (method >= 0 && left->type == right->type) {
    return compareWith(method, n.op, std::move(left), std::move(right), e);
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
    error({Code::OperatorType, loc,
           std::format("operator '{}' cannot combine {} and {}", spelling(op), left->name,
                       right->name),
           mixedHelp(op, left, right)});
    return failed;
  }
  if (!supports(op, left)) {
    error({Code::OperatorType, loc,
           std::format("operator '{}' does not work on {}", spelling(op), left->name),
           missingMethodHelp(op, left)});
    return failed;
  }
  return isComparison(op) ? types_.boolType : left;
}

// a == b calls a.equals(b), and a < b is a.compare(b) < 0, for types that have these methods.
// -1 if there is no such method, or if the operator does the same without a call.
int Checker::comparisonMethod(BinaryOp op, const Type* type) {
  bool isDeclared = type->is(Kind::Struct) || type->is(Kind::Enum);
  if (!isComparison(op) || (supports(op, type) && !isDeclared)) return -1;
  int method = methodOf(type, isEquality(op) ? "equals" : "compare");
  if (method < 0) return -1;
  if (supports(op, type) && declarations_[method].loc.file == preludeFile_) return -1;
  const Type* result = isEquality(op) ? types_.boolType : types_.intType;
  return signatureFor(method, type) == types_.function({type, type}, result) ? method : -1;
}

ExprPtr Checker::compareWith(int method, BinaryOp op, ExprPtr left, ExprPtr right,
                             const syntax::Expr& e) {
  std::vector<ExprPtr> args;
  args.push_back(std::move(left));
  args.push_back(std::move(right));
  ExprPtr call = callMethod(method, std::move(args), e);
  if (op == BinaryOp::Eq) return call;
  if (op == BinaryOp::Ne) return makeExpr(e, types_.boolType, Unary{UnaryOp::Not, std::move(call)});
  ExprPtr zero = makeExpr(e, types_.intType, IntLit{0});
  return makeExpr(e, types_.boolType, Binary{op, std::move(call), std::move(zero)});
}

}  // namespace loonie
