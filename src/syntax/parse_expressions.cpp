#include <charconv>
#include <cstdlib>

#include "syntax/parser_impl.h"

namespace loonie::syntax {
namespace {

struct InfixRule {
  int precedence = 0;  // 0: not an infix operator
  BinaryOp op = BinaryOp::Add;
};

constexpr int kUnaryPrecedence = 7;
constexpr int kPostfixPrecedence = 8;

InfixRule infixRule(Tok kind) {
  switch (kind) {
    case Tok::OrOr: return {1, BinaryOp::Or};
    case Tok::AndAnd: return {2, BinaryOp::And};
    case Tok::EqualEqual: return {3, BinaryOp::Eq};
    case Tok::BangEqual: return {3, BinaryOp::Ne};
    case Tok::Less: return {4, BinaryOp::Lt};
    case Tok::LessEqual: return {4, BinaryOp::Le};
    case Tok::Greater: return {4, BinaryOp::Gt};
    case Tok::GreaterEqual: return {4, BinaryOp::Ge};
    case Tok::Plus: return {5, BinaryOp::Add};
    case Tok::Minus: return {5, BinaryOp::Sub};
    case Tok::Star: return {6, BinaryOp::Mul};
    case Tok::Slash: return {6, BinaryOp::Div};
    case Tok::Percent: return {6, BinaryOp::Mod};
    case Tok::LeftParen:
    case Tok::LeftBracket:
    case Tok::Dot: return {kPostfixPrecedence};
    default: return {};
  }
}

// strtod and not from_chars: Apple's standard library has no float version.
double floatValue(const Token& token) {
  return std::strtod(std::string(token.text).c_str(), nullptr);
}

}  // namespace

// Pratt parsing: read one operand, then keep absorbing operators that bind
// tighter than `minPrecedence`. Passing an operator's own precedence for its
// right side makes it left associative.
ExprPtr Parser::expression(int minPrecedence) {
  Nesting nesting(*this);
  ExprPtr left = prefix();
  while (infixRule(peek().kind).precedence > minPrecedence) {
    nesting.deeper();  // each step wraps `left` in one more node
    left = infix(std::move(left));
  }
  return left;
}

ExprPtr Parser::infix(ExprPtr left) {
  Position start = left->range.begin;
  const Token& op = advance();
  switch (op.kind) {
    case Tok::LeftParen: {
      // Point call errors at the callee, not at the parenthesis.
      Loc loc = std::holds_alternative<Name>(left->node) ? left->loc : op.loc;
      auto args = expressions(Tok::RightParen, "after the arguments");
      return make(start, loc, Call{std::move(left), std::move(args)});
    }
    case Tok::LeftBracket: {
      ExprPtr index = expression();
      expect(Tok::RightBracket, "after the index");
      return make(start, op.loc, Index{std::move(left), std::move(index)});
    }
    case Tok::Dot: {
      Ident name = identifier("after '.'");
      Loc loc = name.loc;
      return make(start, loc, Field{std::move(left), std::move(name)});
    }
    default: {
      InfixRule rule = infixRule(op.kind);
      ExprPtr right = expression(rule.precedence);
      return make(start, op.loc, Binary{rule.op, std::move(left), std::move(right)});
    }
  }
}

ExprPtr Parser::prefix() {
  Position start = begin();
  const Token& token = peek();
  auto leaf = [&](ExprNode node) {
    advance();
    return make(start, token.loc, std::move(node));
  };
  switch (token.kind) {
    case Tok::Int: return leaf(IntLit{intValue(token)});
    case Tok::Float: return leaf(FloatLit{floatValue(token)});
    case Tok::String: return leaf(StringLit{stringValue(token)});
    case Tok::True: return leaf(BoolLit{true});
    case Tok::False: return leaf(BoolLit{false});
    case Tok::Nil: return leaf(NilLit{});
    case Tok::Identifier: return leaf(Name{std::string(token.text)});
    case Tok::Fn: {
      advance();
      auto fn = function({token.loc, "<lambda>"});
      return make(start, token.loc, Lambda{std::move(fn)});
    }
    case Tok::Minus:
    case Tok::Bang: {
      advance();
      UnaryOp op = token.kind == Tok::Minus ? UnaryOp::Negate : UnaryOp::Not;
      ExprPtr operand = expression(kUnaryPrecedence);
      return make(start, token.loc, Unary{op, std::move(operand)});
    }
    case Tok::LeftParen: {
      advance();
      ExprPtr inner = expression();
      expect(Tok::RightParen, "to match '('");
      return inner;
    }
    case Tok::LeftBracket:
      advance();
      return arrayLiteral(start, token.loc);
    default:
      fail({Code::ExpectedExpression, token.loc,
            std::format("expected an expression, found {}", describe(token.kind))});
  }
}

ExprPtr Parser::arrayLiteral(Position begin, Loc loc) {
  if (accept(Tok::RightBracket)) return make(begin, loc, ArrayLit{});
  ExprPtr first = expression();
  if (accept(Tok::Semicolon)) {
    ExprPtr count = expression();
    expect(Tok::RightBracket, "after the array length");
    return make(begin, loc, ArrayFill{std::move(first), std::move(count)});
  }
  ArrayLit array;
  array.items.push_back(std::move(first));
  if (accept(Tok::Comma)) {
    for (ExprPtr& item : expressions(Tok::RightBracket, "after the array items")) {
      array.items.push_back(std::move(item));
    }
  } else {
    expect(Tok::RightBracket, "after the array items");
  }
  return make(begin, loc, std::move(array));
}

// Parses `a, b, ...` up to and including `close`.
std::vector<ExprPtr> Parser::expressions(Tok close, std::string_view where) {
  std::vector<ExprPtr> list;
  while (!at(close)) {
    list.push_back(expression());
    if (!accept(Tok::Comma)) break;
  }
  expect(close, where);
  return list;
}

// --- Literal values ---

int64_t Parser::intValue(const Token& token) {
  int64_t value = 0;
  auto result = std::from_chars(token.text.data(), token.text.data() + token.text.size(), value);
  if (result.ec != std::errc()) {
    report({Code::NumberTooBig, token.loc, "this number does not fit in a 64-bit int"});
  }
  return value;
}

std::string Parser::stringValue(const Token& token) {
  std::string value;
  std::string_view body = token.text.substr(1, token.text.size() - 2);
  for (size_t i = 0; i < body.size(); ++i) {
    if (body[i] != '\\') {
      value += body[i];
      continue;
    }
    switch (body[++i]) {
      case 'n': value += '\n'; break;
      case 't': value += '\t'; break;
      case '"': value += '"'; break;
      case '\\': value += '\\'; break;
      default: {
        Loc loc = token.loc;
        loc.column += static_cast<int>(i);
        loc.length = 2;
        report({Code::UnknownEscape, loc, "unknown escape",
                "the escapes are \\n, \\t, \\\" and \\\\"});
      }
    }
  }
  return value;
}

}  // namespace loonie::syntax
