// The parser itself, shared by the parse_*.cpp files.
#pragma once

#include <algorithm>
#include <format>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "syntax/parser.h"

namespace loonie::syntax {

class Parser {
 public:
  Parser(std::vector<Token> tokens, std::set<std::string> imported, bool repl,
         Diagnostics& diagnostics)
      : tokens_(std::move(tokens)),
        repl_(repl),
        imported_(std::move(imported)),
        diagnostics_(diagnostics) {}

  Block program();

 private:
  // Every later pass walks the tree recursively, so its depth has to be bounded.
  static constexpr int kMaxNesting = 200;

  // Thrown after an error has been reported, and caught where the next statement
  // can start.
  struct SyntaxError {};

  // Counts how deep the tree is getting, and restores the count on scope exit.
  class Nesting {
   public:
    explicit Nesting(Parser& parser) : parser_(parser), saved_(parser.nesting_) { deeper(); }
    ~Nesting() { parser_.nesting_ = saved_; }
    void deeper();

   private:
    Parser& parser_;
    int saved_;
  };

  // Tokens. They are returned by value, because closeAngle() can move them.
  Token peek(size_t ahead = 0) const {
    return tokens_[std::min(pos_ + ahead, tokens_.size() - 1)];
  }
  bool at(Tok kind) const { return peek().kind == kind; }
  Token advance() { return at(Tok::End) ? peek() : tokens_[pos_++]; }
  bool accept(Tok kind);
  Token expect(Tok kind, std::string_view where);
  Ident identifier(std::string_view where);
  // The name of a declaration that can be in an imported file.
  Path path(std::string_view where);
  void semicolon(std::string_view after, std::string help = "");
  std::string found() const;

  // Where a statement stands. The last one in a ValueBlock can be a value without a ';'.
  enum class Where { TopLevel, Block, ValueBlock };

  // Errors
  void report(Diagnostic diagnostic);
  [[noreturn]] void fail(Diagnostic diagnostic);
  [[noreturn]] void failBelowTopLevel(std::string_view what);
  void statementInto(Block& stmts, Where where);
  void skipToNextStatement(size_t start);

  // Building nodes. A node ends where the last token that was read ends.
  Position begin() const { return {peek().loc.line, peek().loc.column}; }
  Position end() const;
  ExprPtr make(Position begin, Loc loc, ExprNode node) const;
  StmtPtr makeStmt(Position begin, Loc loc, StmtNode node) const;

  // Statements
  Block block(Where where = Where::Block);
  StmtPtr statement(Where where);
  StmtPtr importStatement();
  StmtPtr letStatement();
  StmtPtr patternLetStatement();
  StmtPtr patternLetRest(Position start, Loc loc, LetPatternStmt let);
  StmtPtr constStatement();
  StmtPtr whileStatement();
  StmtPtr forStatement();
  StmtPtr functionStatement();
  StmtPtr externStatement();
  StmtPtr structStatement();
  StmtPtr enumStatement();
  StmtPtr implStatement();
  StmtPtr interfaceStatement();
  StmtPtr expressionStatement(Where where);
  StmtPtr simpleStatement();

  // If, match and patterns
  ValueBlock valueBlock();
  ExprPtr ifExpression(Where where);
  void rejectValues(const Expr& e);
  ExprPtr matchExpression();
  bool arm(Match& match);
  Pattern pattern();
  Pattern onePattern();
  static Pattern namedPattern(const Ident& name);
  std::vector<Pattern> patterns();
  bool atPatternLet() const;

  // Functions and types
  std::vector<Param> parameters(Tok close, bool typesOptional = false);
  enum class FunctionKind { Plain, Lambda, InImpl, InInterface, Extern };
  std::unique_ptr<Function> function(Ident name, FunctionKind kind);
  std::vector<TypeParam> typeParameters();
  bool atTypeArguments() const;
  std::vector<Type> typeArguments();
  void closeAngle();
  Type type();
  Type plainType();

  // Expressions
  ExprPtr expression(int minPrecedence = 0);
  ExprPtr prefix();
  ExprPtr infix(ExprPtr left);
  ExprPtr arrayLiteral(Position begin, Loc loc);
  ExprPtr parentheses();
  ExprPtr indexOrSlice(ExprPtr object, Loc loc);
  ExprPtr interpolation();
  std::vector<ExprPtr> expressions(Tok close, std::string_view where);
  int64_t intValue(const Token& token, bool isNegative = false);
  std::string stringValue(const Token& token);
  unsigned char charValue(const Token& token);
  std::string unescape(const Token& token, size_t from, size_t to, bool hasHoles);

  std::vector<Token> tokens_;
  bool repl_;
  std::set<std::string> imported_;  // the names of the imports so far
  bool canImport_ = true;           // only at the start of the file
  Diagnostics& diagnostics_;
  size_t pos_ = 0;
  int nesting_ = 0;
  Position lastError_{0, 0};
};

}  // namespace loonie::syntax
