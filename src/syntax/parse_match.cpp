// if, match and patterns.
#include <algorithm>

#include "syntax/parser_impl.h"

namespace loonie::syntax {

// A block that only gives a value if the last thing in it does. For `{ f(); if a { g(); } }`
// that is not so.
static bool hasValue(const Expr& e) {
  if (const auto* choice = std::get_if<If>(&e.node)) {
    return choice->thenBlock.value || (choice->elseBlock && choice->elseBlock->value);
  }
  if (const auto* match = std::get_if<Match>(&e.node)) {
    return std::ranges::any_of(match->arms, [](const Arm& arm) { return !!arm.body.value; });
  }
  return true;
}

ValueBlock Parser::valueBlock() {
  ValueBlock result{.stmts = block(Where::ValueBlock), .value = {}};
  if (result.stmts.empty() || tokens_[pos_ - 2].kind == Tok::Semicolon) return result;
  auto* last = std::get_if<ExprStmt>(&result.stmts.back()->node);
  if (!last || !hasValue(*last->expr)) return result;
  result.value = std::move(last->expr);
  result.stmts.pop_back();
  return result;
}

// In the middle of a block, nobody uses the value of an `if`. A ';' is missing there.
void Parser::rejectValues(const Expr& e) {
  const auto* choice = std::get_if<If>(&e.node);
  if (!choice) return;
  for (const ValueBlock* block : {&choice->thenBlock, choice->elseBlock ? &*choice->elseBlock : nullptr}) {
    if (!block || !block->value) continue;
    const Expr& value = *block->value;
    if (std::holds_alternative<If>(value.node)) {
      rejectValues(value);
    } else if (!std::holds_alternative<Match>(value.node)) {
      Position end = value.range.end;
      report({Code::UnexpectedToken, {end.line, end.column, 1, e.loc.file},
              "expected ';' after the expression, because nothing uses its value"});
    }
  }
}

// As a statement, the blocks cannot end with a value.
ExprPtr Parser::ifExpression(Where where) {
  Nesting nesting(*this);
  Position start = begin();
  Loc loc = advance().loc;
  If result;
  if (accept(Tok::Let)) {
    result.pattern = std::make_unique<Pattern>(pattern());
    expect(Tok::Equal, "after the pattern");
  }
  result.condition = expression();
  auto branch = [&] {
    return where == Where::ValueBlock ? valueBlock() : ValueBlock{.stmts = block(), .value = {}};
  };
  result.thenBlock = branch();
  if (accept(Tok::Else)) {
    if (at(Tok::If)) {
      Position nextStart = begin();
      Loc nextLoc = peek().loc;
      ExprPtr next = ifExpression(where);
      result.elseBlock.emplace();
      if (hasValue(*next)) {
        result.elseBlock->value = std::move(next);
      } else {
        result.elseBlock->stmts.push_back(
            makeStmt(nextStart, nextLoc, ExprStmt{std::move(next)}));
      }
    } else {
      result.elseBlock = branch();
    }
  }
  return make(start, loc, std::move(result));
}

ExprPtr Parser::matchExpression() {
  Position start = begin();
  Loc loc = advance().loc;
  Match match{.subject = expression(), .arms = {}};
  expect(Tok::LeftBrace, "to start the arms");
  while (!at(Tok::RightBrace) && arm(match)) {
  }
  expect(Tok::RightBrace, "after the arms");
  return make(start, loc, std::move(match));
}

// Returns whether another arm may follow.
bool Parser::arm(Match& match) {
  Arm& arm = match.arms.emplace_back(Arm{.pattern = pattern(), .guard = {}, .body = {}});
  if (accept(Tok::If)) arm.guard = expression();
  expect(Tok::FatArrow, "after the pattern");
  if (at(Tok::LeftBrace)) {
    arm.body = valueBlock();
    accept(Tok::Comma);
    return true;
  }
  StmtPtr stmt = simpleStatement();
  if (auto* expr = std::get_if<ExprStmt>(&stmt->node)) {
    arm.body.value = std::move(expr->expr);
  } else {
    arm.body.stmts.push_back(std::move(stmt));
  }
  return accept(Tok::Comma);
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
