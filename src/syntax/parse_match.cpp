// match and patterns.
#include "syntax/parser_impl.h"

namespace loonie::syntax {

ExprPtr Parser::matchExpression() {
  Position start = begin();
  Loc loc = advance().loc;
  Match match{.subject = expression(), .arms = {}};
  expect(Tok::LeftBrace, "to start the arms");
  while (!at(Tok::RightBrace)) {
    match.arms.push_back(arm());
    bool hasBlock = !match.arms.back().value && tokens_[pos_ - 1].kind == Tok::RightBrace;
    if (!accept(Tok::Comma) && !hasBlock) break;
  }
  expect(Tok::RightBrace, "after the arms");
  return make(start, loc, std::move(match));
}

Arm Parser::arm() {
  Arm arm{.pattern = pattern(), .guard = {}, .value = {}, .body = {}};
  if (accept(Tok::If)) arm.guard = expression();
  expect(Tok::FatArrow, "after the pattern");
  if (at(Tok::LeftBrace)) {
    arm.body = block();
    return arm;
  }
  StmtPtr stmt = simpleStatement();
  if (auto* expr = std::get_if<ExprStmt>(&stmt->node)) {
    arm.value = std::move(expr->expr);
  } else {
    arm.body.push_back(std::move(stmt));
  }
  return arm;
}

Pattern Parser::pattern() {
  Nesting nesting(*this);
  Pattern first = onePattern();
  if (!at(Tok::Or)) return first;
  Pattern any{.loc = first.loc, .kind = Pattern::Kind::OneOf};
  any.parts.push_back(std::move(first));
  while (accept(Tok::Or)) any.parts.push_back(onePattern());
  return any;
}

Pattern Parser::onePattern() {
  Token token = peek();
  Pattern result{.loc = token.loc};
  switch (token.kind) {
    case Tok::Minus:
    case Tok::Int:
    case Tok::Char:
    case Tok::String:
    case Tok::True:
    case Tok::False:
      if (token.kind == Tok::Minus && peek(1).kind != Tok::Int) break;
      result.kind = Pattern::Kind::Literal;
      result.literal = prefix();
      return result;
    case Tok::Identifier: {
      Ident name = identifier("here");
      result = namedPattern(name);
      if (result.kind != Pattern::Kind::Variant) return result;
      if (accept(Tok::Dot)) {
        result.owner = std::move(name.text);
        result.ownerLoc = name.loc;
        name = identifier("after '.'");
        result.loc = name.loc;
      }
      result.name = std::move(name.text);
      if (accept(Tok::LeftParen)) {
        result.hasParts = true;
        result.parts = patterns();
      }
      return result;
    }
    case Tok::LeftParen: {
      advance();
      result.parts = patterns();
      if (result.parts.size() == 1) return std::move(result.parts[0]);
      result.kind = Pattern::Kind::Tuple;
      return result;
    }
    default: break;
  }
  fail({Code::ExpectedPattern, token.loc, std::format("expected a pattern, found {}", found()),
        "a pattern is a literal, a name, a variant such as Some(x), or _ for anything"});
}

// Up to and including the ')'.
std::vector<Pattern> Parser::patterns() {
  std::vector<Pattern> result;
  do {
    result.push_back(pattern());
  } while (accept(Tok::Comma) && !at(Tok::RightParen));
  expect(Tok::RightParen, "after the patterns");
  return result;
}

Pattern Parser::namedPattern(const Ident& name) {
  Pattern result{.loc = name.loc, .kind = Pattern::Kind::Variable, .name = name.text};
  if (name.text == "_") result.kind = Pattern::Kind::Any;
  if (startsWithCapital(name.text)) result.kind = Pattern::Kind::Variant;
  return result;
}

// let (a, b) = ..., let Some(x) = ..., let Shape.Circle(r) = ...
bool Parser::atPatternLet() const {
  Token name = peek(1);
  if (name.kind == Tok::LeftParen) return true;
  Tok after = peek(2).kind;
  return name.kind == Tok::Identifier && startsWithCapital(name.text) &&
         (after == Tok::LeftParen || after == Tok::Dot);
}

}  // namespace loonie::syntax
