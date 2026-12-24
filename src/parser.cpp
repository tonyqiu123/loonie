#include "parser.h"

#include <charconv>
#include <cstdlib>
#include <format>

namespace loonie {
namespace {

// Every later pass walks the tree recursively, so its depth has to be bounded.
constexpr int kMaxNesting = 200;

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

// The operator in `x += 1`, or nothing if this is not a compound assignment.
std::optional<BinaryOp> compoundOperator(Tok kind) {
  switch (kind) {
    case Tok::PlusEqual: return BinaryOp::Add;
    case Tok::MinusEqual: return BinaryOp::Sub;
    case Tok::StarEqual: return BinaryOp::Mul;
    case Tok::SlashEqual: return BinaryOp::Div;
    case Tok::PercentEqual: return BinaryOp::Mod;
    default: return std::nullopt;
  }
}

class Parser {
 public:
  Parser(const std::vector<Token>& tokens, bool lastSemicolonOptional)
      : tokens_(tokens), lastSemicolonOptional_(lastSemicolonOptional) {}

  Block program() {
    Block stmts;
    while (!at(Tok::End)) {
      stmts.push_back(at(Tok::Struct) ? structStatement() : statement());
    }
    return stmts;
  }

 private:
  // --- Token helpers ---

  const Token& peek(size_t ahead = 0) const {
    return tokens_[std::min(pos_ + ahead, tokens_.size() - 1)];
  }
  bool at(Tok kind) const { return peek().kind == kind; }
  const Token& advance() { return at(Tok::End) ? peek() : tokens_[pos_++]; }
  bool accept(Tok kind) {
    if (!at(kind)) return false;
    advance();
    return true;
  }

  const Token& expect(Tok kind, std::string_view where) {
    if (at(kind)) return advance();
    throw CompileError(peek().loc, std::format("expected {} {}, found {}", describe(kind), where,
                                               found()));
  }

  std::string found() const {
    return at(Tok::Identifier) ? std::format("'{}'", peek().text) : describe(peek().kind);
  }

  // A missing ';' is reported right after the previous token, which is where
  // the reader has to type it.
  void semicolon(std::string_view after) {
    if (accept(Tok::Semicolon) || (lastSemicolonOptional_ && at(Tok::End))) return;
    Loc loc = tokens_[pos_ - 1].loc;
    loc.column += loc.length;
    loc.length = 1;
    throw CompileError(loc, std::format("expected ';' after {}, found {}", after, found()));
  }

  // Counts how deep the tree is getting, and restores the count on scope exit.
  class Nesting {
   public:
    explicit Nesting(Parser& parser) : parser_(parser), saved_(parser.nesting_) { deeper(); }
    ~Nesting() { parser_.nesting_ = saved_; }
    void deeper() {
      if (++parser_.nesting_ > kMaxNesting) {
        throw CompileError(parser_.peek().loc, "this code is nested too deeply");
      }
    }

   private:
    Parser& parser_;
    int saved_;
  };

  static ExprPtr make(Loc loc, ExprNode node) {
    return std::make_unique<Expr>(Expr{loc, std::move(node)});
  }
  static StmtPtr makeStmt(Loc loc, StmtNode node) {
    return std::make_unique<Stmt>(Stmt{loc, std::move(node)});
  }

  // --- Statements ---

  Block block() {
    expect(Tok::LeftBrace, "to start a block");
    Block stmts;
    while (!at(Tok::RightBrace) && !at(Tok::End)) stmts.push_back(statement());
    expect(Tok::RightBrace, "to close the block");
    return stmts;
  }

  StmtPtr statement() {
    Nesting nesting(*this);
    Loc loc = peek().loc;
    switch (peek().kind) {
      case Tok::Let: return letStatement();
      case Tok::If: return ifStatement();
      case Tok::While: {
        advance();
        ExprPtr condition = expression();
        return makeStmt(loc, WhileStmt{std::move(condition), block()});
      }
      case Tok::For: return forStatement();
      case Tok::Return: {
        advance();
        bool isBare = at(Tok::Semicolon) || at(Tok::RightBrace) || at(Tok::End);
        ExprPtr value = isBare ? nullptr : expression();
        semicolon("the return statement");
        return makeStmt(loc, ReturnStmt{std::move(value)});
      }
      case Tok::Break:
        advance();
        semicolon("'break'");
        return makeStmt(loc, BreakStmt{});
      case Tok::Continue:
        advance();
        semicolon("'continue'");
        return makeStmt(loc, ContinueStmt{});
      case Tok::LeftBrace: return makeStmt(loc, BlockStmt{block()});
      case Tok::Struct: throw CompileError(loc, "a struct can only be declared at the top level");
      case Tok::Fn:
        if (peek(1).kind == Tok::Identifier) {
          advance();
          const Token& name = advance();
          return makeStmt(name.loc, FnStmt{function(name.loc, std::string(name.text))});
        }
        return expressionStatement();
      default: return expressionStatement();
    }
  }

  StmtPtr letStatement() {
    advance();
    const Token& name = expect(Tok::Identifier, "after 'let'");
    LetStmt let{.name = std::string(name.text)};
    if (accept(Tok::Colon)) let.type = type();
    expect(Tok::Equal, "in the let statement");
    let.init = expression();
    semicolon("the let statement");
    return makeStmt(name.loc, std::move(let));
  }

  StmtPtr ifStatement() {
    Nesting nesting(*this);
    Loc loc = advance().loc;
    IfStmt stmt{.condition = expression()};
    stmt.thenBlock = block();
    if (accept(Tok::Else)) {
      if (at(Tok::If)) {
        stmt.elseBlock.push_back(ifStatement());
      } else {
        stmt.elseBlock = block();
      }
    }
    return makeStmt(loc, std::move(stmt));
  }

  StmtPtr forStatement() {
    advance();
    const Token& name = expect(Tok::Identifier, "after 'for'");
    ForStmt stmt{.name = std::string(name.text)};
    expect(Tok::In, "after the loop variable");
    stmt.from = expression();
    expect(Tok::DotDot, "between the loop bounds");
    stmt.to = expression();
    stmt.body = block();
    return makeStmt(name.loc, std::move(stmt));
  }

  StmtPtr structStatement() {
    advance();
    const Token& name = expect(Tok::Identifier, "after 'struct'");
    expect(Tok::LeftBrace, "to start the fields");
    std::vector<Param> fields = parameters(Tok::RightBrace);
    return makeStmt(name.loc, StructStmt{std::string(name.text), std::move(fields)});
  }

  StmtPtr expressionStatement() {
    Loc loc = peek().loc;
    ExprPtr expr = expression();
    std::optional<BinaryOp> op = compoundOperator(peek().kind);
    if (op || at(Tok::Equal)) {
      const Token& equal = advance();
      AssignStmt assign;
      if (op) assign.compound = {*op, equal.loc};
      bool canAssign = std::holds_alternative<Name>(expr->node) ||
                       std::holds_alternative<Index>(expr->node) ||
                       std::holds_alternative<Field>(expr->node);
      if (!canAssign) {
        throw CompileError(equal.loc, std::format("the left side of '{}' cannot be assigned to",
                                                  equal.text));
      }
      assign.target = std::move(expr);
      assign.value = expression();
      semicolon("the assignment");
      return makeStmt(loc, std::move(assign));
    }
    semicolon("the expression");
    return makeStmt(loc, ExprStmt{std::move(expr)});
  }

  // --- Functions and types ---

  // Parses `name: type, ...` up to and including `close`.
  std::vector<Param> parameters(Tok close) {
    std::vector<Param> params;
    while (!at(close)) {
      const Token& name = expect(Tok::Identifier, "here");
      expect(Tok::Colon, std::format("and a type after '{}'", name.text));
      params.push_back({name.loc, std::string(name.text), type()});
      if (!accept(Tok::Comma)) break;
    }
    expect(close, "after the list");
    return params;
  }

  std::unique_ptr<Function> function(Loc loc, std::string name) {
    auto fn = std::make_unique<Function>();
    fn->loc = loc;
    fn->name = std::move(name);
    expect(Tok::LeftParen, "to start the parameters");
    fn->params = parameters(Tok::RightParen);
    if (accept(Tok::Arrow)) fn->returnType = type();
    fn->body = block();
    return fn;
  }

  TypeSyntax type() {
    Nesting nesting(*this);
    Loc loc = peek().loc;
    if (accept(Tok::LeftBracket)) {
      TypeSyntax array{.loc = loc, .kind = TypeSyntax::Kind::Array};
      array.args.push_back(type());
      expect(Tok::RightBracket, "after the element type");
      return array;
    }
    if (accept(Tok::Fn)) {
      TypeSyntax fn{.loc = loc, .kind = TypeSyntax::Kind::Function};
      expect(Tok::LeftParen, "in the function type");
      while (!at(Tok::RightParen)) {
        fn.args.push_back(type());
        if (!accept(Tok::Comma)) break;
      }
      expect(Tok::RightParen, "after the parameter types");
      if (accept(Tok::Arrow)) fn.returns.push_back(type());
      return fn;
    }
    if (!at(Tok::Identifier)) {
      throw CompileError(loc, std::format("expected a type, found {}", found()));
    }
    return {.loc = loc, .name = std::string(advance().text)};
  }

  // --- Expressions ---

  // Pratt parsing: read one operand, then keep absorbing operators that bind
  // tighter than `minPrecedence`. Passing an operator's own precedence for its
  // right side makes it left associative.
  ExprPtr expression(int minPrecedence = 0) {
    Nesting nesting(*this);
    ExprPtr left = prefix();
    while (infixRule(peek().kind).precedence > minPrecedence) {
      nesting.deeper();  // each step wraps `left` in one more node
      left = infix(std::move(left));
    }
    return left;
  }

  ExprPtr infix(ExprPtr left) {
    const Token& op = advance();
    switch (op.kind) {
      case Tok::LeftParen: {
        // Point call errors at the callee, not at the parenthesis.
        Loc loc = std::holds_alternative<Name>(left->node) ? left->loc : op.loc;
        auto args = expressions(Tok::RightParen, "after the arguments");
        return make(loc, Call{std::move(left), std::move(args)});
      }
      case Tok::LeftBracket: {
        ExprPtr index = expression();
        expect(Tok::RightBracket, "after the index");
        return make(op.loc, Index{std::move(left), std::move(index)});
      }
      case Tok::Dot: {
        const Token& name = expect(Tok::Identifier, "after '.'");
        return make(name.loc, Field{std::move(left), std::string(name.text)});
      }
      default: {
        InfixRule rule = infixRule(op.kind);
        ExprPtr right = expression(rule.precedence);
        return make(op.loc, Binary{rule.op, std::move(left), std::move(right)});
      }
    }
  }

  ExprPtr prefix() {
    const Token& token = advance();
    switch (token.kind) {
      case Tok::Int: return make(token.loc, IntLit{intValue(token)});
      case Tok::Float: return make(token.loc, FloatLit{floatValue(token)});
      case Tok::String: return make(token.loc, StringLit{stringValue(token)});
      case Tok::True: return make(token.loc, BoolLit{true});
      case Tok::False: return make(token.loc, BoolLit{false});
      case Tok::Nil: return make(token.loc, NilLit{});
      case Tok::Identifier: return make(token.loc, Name{std::string(token.text)});
      case Tok::Fn: return make(token.loc, Lambda{function(token.loc, "<lambda>")});
      case Tok::Minus:
      case Tok::Bang: {
        UnaryOp op = token.kind == Tok::Minus ? UnaryOp::Negate : UnaryOp::Not;
        return make(token.loc, Unary{op, expression(kUnaryPrecedence)});
      }
      case Tok::LeftParen: {
        ExprPtr inner = expression();
        expect(Tok::RightParen, "to match '('");
        return inner;
      }
      case Tok::LeftBracket: return arrayLiteral(token.loc);
      default:
        throw CompileError(token.loc,
                           std::format("expected an expression, found {}", describe(token.kind)));
    }
  }

  ExprPtr arrayLiteral(Loc loc) {
    if (accept(Tok::RightBracket)) return make(loc, ArrayLit{});
    ExprPtr first = expression();
    if (accept(Tok::Semicolon)) {
      ExprPtr count = expression();
      expect(Tok::RightBracket, "after the array length");
      return make(loc, ArrayFill{std::move(first), std::move(count)});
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
    return make(loc, std::move(array));
  }

  // Parses `a, b, ...` up to and including `close`.
  std::vector<ExprPtr> expressions(Tok close, std::string_view where) {
    std::vector<ExprPtr> list;
    while (!at(close)) {
      list.push_back(expression());
      if (!accept(Tok::Comma)) break;
    }
    expect(close, where);
    return list;
  }

  // --- Literal values ---

  static int64_t intValue(const Token& token) {
    int64_t value = 0;
    auto result = std::from_chars(token.text.data(), token.text.data() + token.text.size(), value);
    if (result.ec != std::errc()) {
      throw CompileError(token.loc, "this number does not fit in a 64-bit int");
    }
    return value;
  }

  // strtod and not from_chars: Apple's standard library has no float version.
  static double floatValue(const Token& token) {
    return std::strtod(std::string(token.text).c_str(), nullptr);
  }

  static std::string stringValue(const Token& token) {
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
          throw CompileError(loc, "unknown escape", "the escapes are \\n, \\t, \\\" and \\\\");
        }
      }
    }
    return value;
  }

  const std::vector<Token>& tokens_;
  bool lastSemicolonOptional_;
  size_t pos_ = 0;
  int nesting_ = 0;
};

}  // namespace

Block parse(const std::vector<Token>& tokens, bool lastSemicolonOptional) {
  return Parser(tokens, lastSemicolonOptional).program();
}

}  // namespace loonie
