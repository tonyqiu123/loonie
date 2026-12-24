#include <format>
#include <set>

#include "check/builtins.h"
#include "check/checker.h"
#include "check/suggest.h"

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
      return !type->is(Kind::Array) && !type->is(Kind::Function) && !type->is(Kind::Parameter);
    case BinaryOp::Lt:
    case BinaryOp::Le:
    case BinaryOp::Gt:
    case BinaryOp::Ge: return type->isNumber() || type->is(Kind::Char);
    default: return type->is(Kind::Int);
  }
}

}  // namespace

std::string conversionHelp(const Type* want, const Type* got) {
  if (want->is(Kind::Float) && got->is(Kind::Int)) return "use float(...) to convert an int";
  if (want->is(Kind::Int) && got->is(Kind::Float)) {
    return "use int(...) to convert a float, which drops the fraction";
  }
  if (want->is(Kind::String)) return "use str(...) to turn a value into a string";
  return "";
}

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
    bool isMatch = std::holds_alternative<syntax::Match>(e.node);
    return fail(e, {Code::NoValue, e.loc,
                    isMatch ? "this match does not give a value"
                            : "this call does not return a value"});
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

ExprPtr Checker::infer(const syntax::CharLit& n, const syntax::Expr& e, const Type*) {
  return makeExpr(e, types_.charType, IntLit{n.value});
}

ExprPtr Checker::infer(const syntax::StringLit& n, const syntax::Expr& e, const Type*) {
  return makeExpr(e, types_.stringType, StringLit{n.value});
}

// f"a {x} b" becomes "a " + str(x) + " b".
ExprPtr Checker::infer(const syntax::Interpolation& n, const syntax::Expr& e, const Type*) {
  ExprPtr result;
  auto add = [&](ExprPtr piece) {
    if (!result) {
      result = std::move(piece);
      return;
    }
    Binary both{BinaryOp::Add, std::move(result), std::move(piece)};
    result = makeExpr(e, types_.stringType, std::move(both));
  };
  for (size_t i = 0; i < n.texts.size(); ++i) {
    if (!n.texts[i].empty()) add(makeExpr(e, types_.stringType, StringLit{n.texts[i]}));
    if (i == n.values.size()) break;
    const syntax::Expr& hole = *n.values[i];
    ExprPtr value = infer(hole);
    if (!value->type->is(Kind::String)) {
      value = makeExpr(hole, types_.stringType, builtinCallOf(Builtin::Str, std::move(value)));
    }
    add(std::move(value));
  }
  return result;
}

ExprPtr Checker::infer(const syntax::NilLit&, const syntax::Expr& e, const Type* expected) {
  if (!expected || expected->hasUnknown) {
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

ExprPtr Checker::infer(const syntax::Name& n, const syntax::Expr& e, const Type* expected) {
  if (std::optional<Callee> callee = calleeOf(e, expected)) return valueOf(*callee, e, expected);
  Symbol* symbol = lookup(n.name);
  bool isKnown = symbol ? !symbol->type->hasError : builtinNamed(n.name) != nullptr;
  if (isKnown && !n.typeArgs.empty()) {
    return fail(e, {Code::TypeArguments, e.loc,
                    std::format("'{}' takes no type arguments", n.name)});
  }
  if (!symbol) return undefined(e, n.name);
  if (symbol->kind != Symbol::Kind::Constant) return makeExpr(e, symbol->type, Name{symbol});
  ExprPtr value = makeExpr(e, symbol->type, NilLit{});
  std::visit(
      [&](const auto& literal) {
        if constexpr (std::is_assignable_v<ExprNode&, decltype(literal)>) value->node = literal;
      },
      symbol->constant);
  return value;
}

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
           left->is(Kind::Parameter) ? std::format("{} can be any type", left->name)
           : left->is(Kind::Enum)    ? "use match to look inside"
                                     : ""});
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
  } else if (type->is(Kind::String)) {
    type = types_.charType;
  } else if (!type->hasError) {
    return fail(e, {Code::NotIndexable, object->loc,
                    std::format("cannot index into {}", type->name)});
  }
  return makeExpr(e, type, Index{std::move(object), std::move(index)});
}

ExprPtr Checker::infer(const syntax::Slice& n, const syntax::Expr& e, const Type*) {
  ExprPtr object = infer(*n.object);
  const Type* type = object->type;
  if (!type->is(Kind::Array) && !type->is(Kind::String) && !type->hasError) {
    error({Code::NotIndexable, object->loc, std::format("cannot take a slice of {}", type->name)});
    type = types_.errorType;
  }
  Call slice = builtinCallOf(Builtin::Slice, std::move(object));
  slice.args.push_back(n.from ? expect(*n.from, types_.intType, "the start of the slice")
                              : makeExpr(e, types_.intType, IntLit{0}));
  if (n.to) slice.args.push_back(expect(*n.to, types_.intType, "the end of the slice"));
  return makeExpr(e, type, std::move(slice));
}

ExprPtr Checker::infer(const syntax::Field& n, const syntax::Expr& e, const Type* expected) {
  if (std::optional<Callee> callee = calleeOf(e, expected)) return valueOf(*callee, e, expected);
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
  const Type* hint = element;
  if (element && element->hasUnknown) element = nullptr;  // the first item decides
  if (!element && n.items.empty()) {
    return fail(e, {Code::UnclearType, e.loc, "cannot tell the element type of this empty array",
                    "write the type, as in let items: [int] = [];"});
  }
  for (const auto& item : n.items) {
    array.items.push_back(element ? expect(*item, element, "every array item")
                                  : infer(*item, hint));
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

ExprPtr Checker::infer(const syntax::Lambda& n, const syntax::Expr& e, const Type* expected) {
  const syntax::Function& fn = *n.function;
  bool isHint = expected && expected->is(Kind::Function);
  if (isHint && expected->params.size() != fn.params.size()) {
    error({Code::WrongType, e.loc,
           std::format("this function takes {}, but one that takes {} is needed here",
                       count(fn.params.size(), "parameter"), expected->params.size())});
    expected = types_.errorType;
    isHint = false;
  }
  Types params;
  for (size_t i = 0; i < fn.params.size(); ++i) {
    const auto& [name, type] = fn.params[i];
    if (type) {
      params.push_back(resolve(*type));
    } else if (isHint && !expected->params[i]->hasUnknown) {
      params.push_back(expected->params[i]);
    } else {
      if (!expected || !expected->hasError) {
        error({Code::UnclearType, name.loc,
               std::format("cannot tell the type of parameter '{}'", name.text),
               std::format("write it, as in fn({}: int)", name.text)});
      }
      params.push_back(types_.errorType);
    }
  }
  const Type* returnType = fn.result ? nullptr : types_.voidType;
  if (fn.returnType) {
    returnType = resolve(*fn.returnType);
  } else if (fn.result && isHint && !expected->returnType->hasUnknown) {
    returnType = expected->returnType;
  }
  auto function = this->function(fn, params, returnType);
  const Type* type = function->type;
  return makeExpr(e, type, Lambda{std::move(function)});
}

}  // namespace loonie
