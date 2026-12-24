#include <charconv>
#include <cstdlib>

#include "syntax/parser_impl.h"

namespace loonie::syntax {
namespace {

struct InfixRule {
  int precedence = 0;  // 0: not an infix operator
  BinaryOp op = BinaryOp::Add;
};

constexpr int kUnaryPrecedence = 11;
constexpr int kPostfixPrecedence = 12;

// The bit operators bind tighter than comparisons, unlike in C, so x & 1 == 0
// means (x & 1) == 0.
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
    case Tok::Or: return {5, BinaryOp::BitOr};
    case Tok::Caret: return {6, BinaryOp::BitXor};
    case Tok::And: return {7, BinaryOp::BitAnd};
    case Tok::ShiftLeft: return {8, BinaryOp::ShiftLeft};
    case Tok::ShiftRight: return {8, BinaryOp::ShiftRight};
    case Tok::ShiftRightZero: return {8, BinaryOp::ShiftRightZero};
    case Tok::Plus: return {9, BinaryOp::Add};
    case Tok::Minus: return {9, BinaryOp::Sub};
    case Tok::Star: return {10, BinaryOp::Mul};
    case Tok::Slash: return {10, BinaryOp::Div};
    case Tok::Percent: return {10, BinaryOp::Mod};
    case Tok::LeftParen:
    case Tok::LeftBracket:
    case Tok::Question:
    case Tok::Dot: return {kPostfixPrecedence};
    default: return {};
  }
}

std::string withoutUnderscores(std::string_view digits) {
  std::string text(digits);
  std::erase(text, '_');
  return text;
}

// strtod and not from_chars: Apple's standard library has no float version.
double floatValue(const Token& token) {
  return std::strtod(withoutUnderscores(token.text).c_str(), nullptr);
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
  Token op = advance();
  switch (op.kind) {
    case Tok::LeftParen: {
      // Point call errors at the callee, not at the parenthesis.
      Loc loc = std::holds_alternative<Name>(left->node) ? left->loc : op.loc;
      auto args = expressions(Tok::RightParen, "after the arguments");
      return make(start, loc, Call{std::move(left), std::move(args)});
    }
    case Tok::LeftBracket: return indexOrSlice(std::move(left), op.loc);
    case Tok::Question: return make(start, op.loc, Try{std::move(left)});
    case Tok::Dot: {
      // tuple.0, or object.name
      Ident name{peek().loc, std::string(peek().text)};
      if (!accept(Tok::Int)) name = identifier("after '.'");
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
  Token token = peek();
  auto leaf = [&](ExprNode node) {
    advance();
    return make(start, token.loc, std::move(node));
  };
  switch (token.kind) {
    case Tok::Int: return leaf(IntLit{intValue(token)});
    case Tok::Float: return leaf(FloatLit{floatValue(token)});
    case Tok::Char: return leaf(CharLit{charValue(token)});
    case Tok::String: return leaf(StringLit{stringValue(token)});
    case Tok::TextStart: return interpolation();
    case Tok::True: return leaf(BoolLit{true});
    case Tok::False: return leaf(BoolLit{false});
    case Tok::Identifier: {
      auto [loc, module, text, moduleLoc] = path("here");
      Name name{std::move(text), {}, std::move(module), moduleLoc};
      if (atTypeArguments()) name.typeArgs = typeArguments();
      return make(start, loc, std::move(name));
    }
    case Tok::If: return ifExpression(Where::ValueBlock);
    case Tok::Match: return matchExpression();
    case Tok::Fn: {
      Loc loc = advance().loc;
      auto fn = function({loc, "<lambda>"}, FunctionKind::Lambda);
      return make(start, loc, Lambda{std::move(fn)});
    }
    case Tok::Minus:
      // The smallest int can only be written with its sign. In -2.x() and the like the
      // sign belongs to the result, so those take the usual way.
      if (peek(1).kind == Tok::Int &&
          infixRule(peek(2).kind).precedence < kPostfixPrecedence) {
        advance();
        int64_t value = intValue(peek(), true);
        advance();
        return make(start, token.loc, IntLit{value});
      }
      [[fallthrough]];
    case Tok::Tilde:
    case Tok::Bang: {
      advance();
      UnaryOp op = token.kind == Tok::Minus  ? UnaryOp::Negate
                   : token.kind == Tok::Bang ? UnaryOp::Not
                                             : UnaryOp::BitNot;
      ExprPtr operand = expression(kUnaryPrecedence);
      return make(start, token.loc, Unary{op, std::move(operand)});
    }
    case Tok::LeftParen: return parentheses();
    case Tok::LeftBracket:
      advance();
      return arrayLiteral(start, token.loc);
    default:
      fail({Code::ExpectedExpression, token.loc,
            std::format("expected an expression, found {}", describe(token.kind))});
  }
}

// (a) is only a, and (a, b) is a tuple.
ExprPtr Parser::parentheses() {
  Position start = begin();
  Loc loc = advance().loc;
  ExprPtr first = expression();
  if (!accept(Tok::Comma)) {
    expect(Tok::RightParen, "to match '('");
    return first;
  }
  TupleLit tuple;
  tuple.items.push_back(std::move(first));
  do {
    tuple.items.push_back(expression());
  } while (accept(Tok::Comma) && !at(Tok::RightParen));
  expect(Tok::RightParen, "after the items of the tuple");
  return make(start, loc, std::move(tuple));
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

// After `object[`.
ExprPtr Parser::indexOrSlice(ExprPtr object, Loc loc) {
  Position start = object->range.begin;
  ExprPtr from = at(Tok::DotDot) ? nullptr : expression();
  if (!accept(Tok::DotDot)) {
    expect(Tok::RightBracket, "after the index");
    return make(start, loc, Index{std::move(object), std::move(from)});
  }
  ExprPtr to = at(Tok::RightBracket) ? nullptr : expression();
  expect(Tok::RightBracket, "after the slice");
  return make(start, loc, Slice{std::move(object), std::move(from), std::move(to)});
}

ExprPtr Parser::interpolation() {
  Position start = begin();
  Loc loc = peek().loc;
  Interpolation result;
  Token text = advance();
  result.texts.push_back(unescape(text, 2, text.text.size() - 1, true));
  while (text.kind != Tok::TextEnd) {
    result.values.push_back(expression());
    if (!at(Tok::TextMiddle) && !at(Tok::TextEnd)) {
      fail({Code::UnexpectedToken, peek().loc,
            std::format("expected '}}' after the value, found {}", found())});
    }
    text = advance();
    result.texts.push_back(unescape(text, 1, text.text.size() - 1, true));
  }
  return make(start, loc, std::move(result));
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

int64_t Parser::intValue(const Token& token, bool isNegative) {
  std::string text = withoutUnderscores(token.text);
  int base = text.starts_with("0x") ? 16 : text.starts_with("0b") ? 2 : 10;
  const char* start = text.data() + (base == 10 ? 0 : 2);
  const char* end = text.data() + text.size();
  uint64_t value = 0;
  auto result = std::from_chars(start, end, value, base);
  if (result.ec == std::errc::invalid_argument ||
      (result.ec == std::errc() && result.ptr != end)) {
    report({Code::BadNumber, token.loc,
            std::format("this is not a number in base {}", base)});
    return 0;
  }
  // 0x and 0b spell out all 64 bits, so 0xffffffffffffffff is -1.
  uint64_t largest = base != 10 ? UINT64_MAX : uint64_t{INT64_MAX} + isNegative;
  if (result.ec != std::errc() || value > largest) {
    report({Code::NumberTooBig, token.loc, "this number does not fit in a 64-bit int"});
    return 0;
  }
  return static_cast<int64_t>(isNegative ? 0 - value : value);
}

std::string Parser::stringValue(const Token& token) {
  if (token.text[0] == '`') return std::string(token.text.substr(1, token.text.size() - 2));
  bool isText = token.text[0] == 'f';  // f"..." without any {value}
  return unescape(token, isText ? 2 : 1, token.text.size() - 1, isText);
}

unsigned char Parser::charValue(const Token& token) {
  std::string value = unescape(token, 1, token.text.size() - 1, false);
  if (value.size() != 1) {
    report({Code::BadCharLiteral, token.loc, "a character literal holds exactly one byte",
            value.empty() ? "" : "use a string for more than one: \"...\""});
    return 0;
  }
  return static_cast<unsigned char>(value[0]);
}

// The value of token.text[from..to]. In an f"..." literal {{ and }} are braces.
std::string Parser::unescape(const Token& token, size_t from, size_t to, bool hasHoles) {
  std::string value;
  std::string_view text = token.text.substr(0, to);
  auto place = [&](size_t offset, int length) {
    Loc loc = token.loc;
    loc.column += static_cast<int>(offset);
    loc.length = length;
    return loc;
  };
  for (size_t i = from; i < to; ++i) {
    char c = text[i];
    if (hasHoles && (c == '{' || c == '}')) {
      if (i + 1 < to && text[i + 1] == c) {
        ++i;
      } else {
        report({Code::UnexpectedCharacter, place(i, 1),
                "a single '}' in f\"...\"", "write }} for a brace"});
      }
    }
    if (c != '\\') {
      value += c;
      continue;
    }
    size_t start = i++;
    switch (text[i]) {
      case 'n': value += '\n'; break;
      case 't': value += '\t'; break;
      case 'r': value += '\r'; break;
      case '0': value += '\0'; break;
      case '"': value += '"'; break;
      case '\'': value += '\''; break;
      case '\\': value += '\\'; break;
      case 'x': {
        unsigned char byte = 0;
        const char* digits = text.data() + i + 1;
        const char* most = digits + std::min<size_t>(2, to - i - 1);
        auto [end, error] = std::from_chars(digits, most, byte, 16);
        if (error == std::errc() && end == digits + 2) {
          value += static_cast<char>(byte);
          i += 2;
          break;
        }
        [[fallthrough]];
      }
      default:
        value += text[i];
        report({Code::UnknownEscape, place(start, 2), "unknown escape",
                "the escapes are \\n, \\t, \\r, \\0, \\\", \\', \\\\ and \\x41 for the byte 0x41"});
    }
  }
  return value;
}

}  // namespace loonie::syntax
