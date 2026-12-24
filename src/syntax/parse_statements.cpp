#include <algorithm>

#include "syntax/parser_impl.h"

namespace loonie::syntax {
namespace {

// The operator in `x += 1`, or nothing if this is not a compound assignment.
std::optional<BinaryOp> compoundOperator(Tok kind) {
  switch (kind) {
    case Tok::PlusEqual: return BinaryOp::Add;
    case Tok::MinusEqual: return BinaryOp::Sub;
    case Tok::StarEqual: return BinaryOp::Mul;
    case Tok::SlashEqual: return BinaryOp::Div;
    case Tok::PercentEqual: return BinaryOp::Mod;
    case Tok::AndEqual: return BinaryOp::BitAnd;
    case Tok::OrEqual: return BinaryOp::BitOr;
    case Tok::CaretEqual: return BinaryOp::BitXor;
    case Tok::ShiftLeftEqual: return BinaryOp::ShiftLeft;
    case Tok::ShiftRightEqual: return BinaryOp::ShiftRight;
    case Tok::ShiftRightZeroEqual: return BinaryOp::ShiftRightZero;
    default: return std::nullopt;
  }
}

bool startsStatement(Tok kind) {
  switch (kind) {
    case Tok::Import:
    case Tok::Let:
    case Tok::Const:
    case Tok::Fn:
    case Tok::Extern:
    case Tok::Struct:
    case Tok::Enum:
    case Tok::Impl:
    case Tok::Interface:
    case Tok::If:
    case Tok::While:
    case Tok::For:
    case Tok::Return:
    case Tok::Break:
    case Tok::Continue: return true;
    default: return false;
  }
}

// After a '}', these mean that it closed a lambda inside an expression.
bool continuesExpression(Tok kind) {
  return kind == Tok::Semicolon || kind == Tok::Comma || kind == Tok::RightParen ||
         kind == Tok::RightBracket;
}

}  // namespace

// --- Tokens ---

bool Parser::accept(Tok kind) {
  if (!at(kind)) return false;
  advance();
  return true;
}

Token Parser::expect(Tok kind, std::string_view where) {
  if (at(kind)) return advance();
  fail({Code::UnexpectedToken, peek().loc,
        std::format("expected {} {}, found {}", describe(kind), where, found())});
}

Ident Parser::identifier(std::string_view where) {
  Token name = expect(Tok::Identifier, where);
  return {name.loc, std::string(name.text)};
}

std::string Parser::found() const {
  return at(Tok::Identifier) ? std::format("'{}'", peek().text) : describe(peek().kind);
}

// A missing ';' is reported right after the previous token, which is where the
// reader has to type it. Nothing has to be skipped then.
void Parser::semicolon(std::string_view after, std::string help) {
  if (accept(Tok::Semicolon) || (repl_ && at(Tok::End))) return;
  Loc loc{end().line, end().column, 1, peek().loc.file};
  report({Code::UnexpectedToken, loc,
          std::format("expected ';' after {}, found {}", after, found()), std::move(help)});
  if (peek().loc.line == loc.line) throw SyntaxError();
}

// --- Errors ---

// Only the first error at one place is news. Several open blocks, for example, all
// miss their '}' at the end of the file.
void Parser::report(Diagnostic diagnostic) {
  Position place{diagnostic.loc.line, diagnostic.loc.column};
  if (place.line == lastError_.line && place.column == lastError_.column) return;
  lastError_ = place;
  diagnostics_.add(std::move(diagnostic));
}

void Parser::fail(Diagnostic diagnostic) {
  report(std::move(diagnostic));
  throw SyntaxError();
}

void Parser::Nesting::deeper() {
  if (++parser_.nesting_ <= kMaxNesting) return;
  parser_.report({Code::NestedTooDeeply, parser_.peek().loc, "this code is nested too deeply"});
  // Nobody wrote this by hand, so there is no point in reading on.
  parser_.pos_ = parser_.tokens_.size() - 1;
  parser_.lastError_ = parser_.begin();
  throw SyntaxError();
}

// Reads one statement. If it has an error, finds the place where the next one
// starts.
void Parser::statementInto(Block& stmts, Where where) {
  size_t start = pos_;
  try {
    stmts.push_back(statement(where));
  } catch (const SyntaxError&) {
    skipToNextStatement(start);
  }
}

// Goes on after the next ';' or the end of the next block, or stops before a
// keyword that starts a statement or the '}' that closes the block around it.
// `start` is where the failed statement began; at least one token is skipped.
void Parser::skipToNextStatement(size_t start) {
  int depth = 0;  // of the braces that this statement has opened
  for (size_t i = start; i < pos_; ++i) {
    if (tokens_[i].kind == Tok::LeftBrace) ++depth;
    if (tokens_[i].kind == Tok::RightBrace) --depth;
  }
  for (; !at(Tok::End); advance()) {
    Tok kind = peek().kind;
    if (kind == Tok::LeftBrace) ++depth;
    if (depth == 0) {
      if (kind == Tok::RightBrace) return;
      if (startsStatement(kind) && pos_ > start) return;
      if (kind == Tok::Semicolon) {
        advance();
        return;
      }
    } else if (kind == Tok::RightBrace && --depth == 0 && !continuesExpression(peek(1).kind)) {
      advance();
      return;
    }
  }
}

// --- Building nodes ---

Position Parser::end() const {
  if (pos_ == 0) return begin();
  const Token& last = tokens_[pos_ - 1];
  auto lines = static_cast<int>(std::ranges::count(last.text, '\n'));
  if (lines == 0) return {last.loc.line, last.loc.column + last.loc.length};
  auto length = static_cast<int>(last.text.size() - last.text.rfind('\n'));  // of `...`
  return {last.loc.line + lines, length};
}

ExprPtr Parser::make(Position begin, Loc loc, ExprNode node) const {
  return std::make_unique<Expr>(Expr{loc, {begin, end()}, std::move(node)});
}

StmtPtr Parser::makeStmt(Position begin, Loc loc, StmtNode node) const {
  return std::make_unique<Stmt>(Stmt{loc, {begin, end()}, std::move(node)});
}

// --- Statements ---

Block Parser::program() {
  Block stmts;
  while (!at(Tok::End)) {
    if (at(Tok::RightBrace)) {
      report({Code::UnexpectedToken, peek().loc, "this '}' closes nothing"});
      advance();
      continue;
    }
    statementInto(stmts, Where::TopLevel);
  }
  return stmts;
}

Block Parser::block(Where where) {
  Loc open = expect(Tok::LeftBrace, "to start a block").loc;
  Block stmts;
  while (!at(Tok::RightBrace) && !at(Tok::End)) statementInto(stmts, where);
  if (accept(Tok::RightBrace)) return stmts;
  fail({Code::UnexpectedToken, peek().loc, "expected '}' to close the block, found end of file", "",
        {{open, "the block starts here"}}});
}

StmtPtr Parser::statement(Where where) {
  Nesting nesting(*this);
  bool topLevel = where == Where::TopLevel;
  Position start = begin();
  Loc loc = peek().loc;
  if (at(Tok::Import)) {
    if (!topLevel || !canImport_) {
      fail({Code::NotAtTopLevel, loc, "an import has to stand at the start of the file"});
    }
    return importStatement();
  }
  canImport_ = repl_;
  switch (peek().kind) {
    case Tok::Let: return atPatternLet() ? patternLetStatement() : letStatement();
    case Tok::Const: return constStatement();
    case Tok::If: {
      ExprPtr choice = ifExpression(where);
      if (!at(Tok::RightBrace)) rejectValues(*choice);
      return makeStmt(start, loc, ExprStmt{std::move(choice)});
    }
    case Tok::While: return whileStatement();
    case Tok::For: return forStatement();
    case Tok::Match: {
      ExprPtr match = matchExpression();
      return makeStmt(start, loc, ExprStmt{std::move(match)});
    }
    case Tok::LeftBrace: {
      Block body = block();
      return makeStmt(start, loc, BlockStmt{std::move(body)});
    }
    case Tok::Struct:
      if (!topLevel) failBelowTopLevel("a struct");
      return structStatement();
    case Tok::Enum:
      if (!topLevel) failBelowTopLevel("an enum");
      return enumStatement();
    case Tok::Impl:
      if (!topLevel) failBelowTopLevel("an impl");
      return implStatement();
    case Tok::Interface:
      if (!topLevel) failBelowTopLevel("an interface");
      return interfaceStatement();
    case Tok::Extern:
      if (!topLevel) failBelowTopLevel("an external function");
      return externStatement();
    case Tok::Fn:
      if (peek(1).kind != Tok::Identifier) return expressionStatement(where);
      if (!topLevel && peek(2).kind == Tok::Less) {
        advance();
        failBelowTopLevel("a generic function");
      }
      return functionStatement();
    default: return expressionStatement(where);
  }
}

void Parser::failBelowTopLevel(std::string_view what) {
  fail({Code::NotAtTopLevel, peek().loc,
        std::format("{} can only be declared at the top level", what)});
}

StmtPtr Parser::letStatement() {
  Position start = begin();
  advance();
  LetStmt let{.name = identifier("after 'let'")};
  if (accept(Tok::Colon)) let.type = type();
  expect(Tok::Equal, "in the let statement");
  let.init = expression();
  Loc loc = let.name.loc;
  if (at(Tok::Else) && !let.type) {  // let None = ... else { ... }
    return patternLetRest(start, loc, {namedPattern(let.name), {}, std::move(let.init), {}});
  }
  semicolon("the let statement");
  return makeStmt(start, loc, std::move(let));
}

StmtPtr Parser::patternLetStatement() {
  Position start = begin();
  Loc loc = advance().loc;
  LetPatternStmt let{.pattern = pattern(), .type = {}, .init = {}, .elseBlock = {}};
  if (accept(Tok::Colon)) let.type = type();
  expect(Tok::Equal, "after the pattern");
  let.init = expression();
  return patternLetRest(start, loc, std::move(let));
}

StmtPtr Parser::patternLetRest(Position start, Loc loc, LetPatternStmt let) {
  if (accept(Tok::Else)) let.elseBlock = block();
  semicolon("the let statement");
  return makeStmt(start, loc, std::move(let));
}

StmtPtr Parser::constStatement() {
  Position start = begin();
  advance();
  ConstStmt constant{.name = identifier("after 'const'")};
  if (accept(Tok::Colon)) constant.type = type();
  expect(Tok::Equal, "in the const statement");
  constant.init = expression();
  semicolon("the const statement");
  Loc loc = constant.name.loc;
  return makeStmt(start, loc, std::move(constant));
}

StmtPtr Parser::whileStatement() {
  Position start = begin();
  Loc loc = advance().loc;
  if (accept(Tok::Let)) {
    WhileLetStmt stmt{.pattern = pattern()};
    expect(Tok::Equal, "after the pattern");
    stmt.value = expression();
    stmt.body = block();
    return makeStmt(start, loc, std::move(stmt));
  }
  WhileStmt stmt{.condition = expression()};
  stmt.body = block();
  return makeStmt(start, loc, std::move(stmt));
}

StmtPtr Parser::forStatement() {
  Position start = begin();
  advance();
  Loc loc = peek().loc;
  auto item = [&](std::string_view where) {
    if (at(Tok::LeftParen)) return pattern();
    Ident name = identifier(where);
    return Pattern{.loc = name.loc, .kind = Pattern::Kind::Variable, .name = std::move(name.text)};
  };
  ForEachStmt each{.index = {}, .item = item("after 'for'"), .items = {}, .body = {}};
  bool isName = each.item.kind == Pattern::Kind::Variable;
  if (isName && accept(Tok::Comma)) {
    each.index = Ident{loc, std::move(each.item.name)};
    each.item = item("after ','");
  }
  expect(Tok::In, "after the loop variable");
  each.items = expression();
  if (isName && !each.index && accept(Tok::DotDot)) {
    ForStmt range{.name = {loc, std::move(each.item.name)}, .from = std::move(each.items),
                  .to = expression(), .body = {}};
    range.body = block();
    return makeStmt(start, loc, std::move(range));
  }
  each.body = block();
  return makeStmt(start, loc, std::move(each));
}

StmtPtr Parser::expressionStatement(Where where) {
  std::string_view what = at(Tok::Return)     ? "the return statement"
                          : at(Tok::Break)    ? "'break'"
                          : at(Tok::Continue) ? "'continue'"
                                              : "";
  StmtPtr stmt = simpleStatement();
  bool isValue = std::holds_alternative<ExprStmt>(stmt->node);
  if (where == Where::ValueBlock && isValue && at(Tok::RightBrace)) return stmt;
  // Somebody who comes from Rust may have meant the result, unless it is a call.
  bool isResult = isValue && at(Tok::RightBrace) &&
                  !std::holds_alternative<Call>(std::get<ExprStmt>(stmt->node).expr->node);
  bool isAssignment = std::holds_alternative<AssignStmt>(stmt->node);
  semicolon(!what.empty() ? what : isAssignment ? "the assignment" : "the expression",
            isResult ? "a function gives back a value with 'return'" : "");
  stmt->range.end = end();
  return stmt;
}

static bool isPlace(const Expr& e, bool canBeTuple) {
  if (const auto* tuple = std::get_if<TupleLit>(&e.node); tuple && canBeTuple) {
    return std::ranges::all_of(tuple->items, [](auto& item) { return isPlace(*item, false); });
  }
  return std::holds_alternative<Name>(e.node) || std::holds_alternative<Index>(e.node) ||
         std::holds_alternative<Field>(e.node);
}

// A statement without its ';'. The arm of a match can be one, too.
StmtPtr Parser::simpleStatement() {
  Position start = begin();
  Loc loc = peek().loc;
  if (accept(Tok::Break)) return makeStmt(start, loc, BreakStmt{});
  if (accept(Tok::Continue)) return makeStmt(start, loc, ContinueStmt{});
  if (accept(Tok::Return)) {
    bool isBare = at(Tok::Semicolon) || at(Tok::Comma) || at(Tok::RightBrace) || at(Tok::End);
    return makeStmt(start, loc, ReturnStmt{isBare ? nullptr : expression()});
  }
  ExprPtr expr = expression();
  std::optional<BinaryOp> op = compoundOperator(peek().kind);
  if (!op && !at(Tok::Equal)) return makeStmt(start, loc, ExprStmt{std::move(expr)});
  Token equal = advance();
  if (!isPlace(*expr, !op)) {
    fail({Code::CannotAssign, equal.loc,
          std::format("the left side of '{}' cannot be assigned to", equal.text)});
  }
  AssignStmt assign{.target = std::move(expr), .value = expression(), .compound = {}};
  if (op) assign.compound = {*op, equal.loc};
  return makeStmt(start, loc, std::move(assign));
}

}  // namespace loonie::syntax

namespace loonie {

syntax::Block parse(std::vector<Token> tokens, Diagnostics& diagnostics) {
  return syntax::Parser(std::move(tokens), {}, false, diagnostics).program();
}

syntax::Block parseReplInput(std::vector<Token> tokens, std::set<std::string> imported,
                             Diagnostics& diagnostics) {
  return syntax::Parser(std::move(tokens), std::move(imported), true, diagnostics).program();
}

}  // namespace loonie
