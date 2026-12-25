#include "format.h"

#include <algorithm>
#include <format>
#include <limits>
#include <map>
#include <set>
#include <stdexcept>

#include "doc.h"
#include "syntax/lexer.h"
#include "syntax/parser.h"
#include "walk.h"

// The formatter prints the tokens, because only they come with every bracket, comment
// and way to write a number. The syntax tree tells it what a token alone does not:
// which operators join two values, and how loosely. The rest of the grammar it needs is
// where statements end and which braces hold statements, so most new syntax works
// without new code here.

namespace loonie {
namespace {

constexpr int kWidth = 100;

struct Comment {
  std::string text;
  bool blankBefore;
};

// A token with the comments around it.
struct Piece {
  Tok kind;
  std::string text;
  int line;
  bool blankBefore = false;       // an empty line before it, or before its comments
  std::vector<Comment> comments;  // on lines of their own before it
  std::string lineComment;        // behind it, up to the end of its line
  int looseness = 0;              // of a binary operator: a line breaks at the largest first
  bool isChoice = false;          // an `if` with blocks, and not the guard of a pattern
};

std::string trimmed(std::string_view text) {
  return std::string(text.substr(0, text.find_last_not_of(" \t\r") + 1));
}

std::vector<Piece> addComments(const Source& source, const std::vector<Token>& tokens) {
  std::vector<Piece> pieces;
  size_t end = 0;  // of the token before
  for (const Token& token : tokens) {
    size_t start = token.text.data() - source.text.data();
    Piece piece{.kind = token.kind, .text = std::string(token.text), .line = token.loc.line};
    // Between two tokens there are only blanks, line breaks and comments.
    int newLines = 0;
    for (size_t i = end; i < start; ++i) {
      if (source.text[i] == '\n') ++newLines;
      if (source.text[i] != '/') continue;
      size_t stop = std::min(source.text.find('\n', i), start);
      std::string text = trimmed(std::string_view(source.text).substr(i, stop - i));
      if (newLines == 0 && !pieces.empty()) {
        pieces.back().lineComment = text;
      } else {
        piece.comments.push_back({text, newLines > 1});
      }
      newLines = 0;
      i = stop - 1;
    }
    piece.blankBefore = newLines > 1;
    pieces.push_back(std::move(piece));
    end = start + token.text.size();
  }
  return pieces;
}

// A text such as f"{a} and {b}" opens, continues and closes like a pair of brackets.
// A < that compares nothing opens a list of types.
bool isOpen(const Piece& piece) {
  return piece.kind == Tok::LeftParen || piece.kind == Tok::LeftBracket ||
         piece.kind == Tok::LeftBrace || piece.kind == Tok::TextStart ||
         (piece.kind == Tok::Less && piece.looseness == 0);
}
bool isClose(const Piece& piece) {
  return piece.kind == Tok::RightParen || piece.kind == Tok::RightBracket ||
         piece.kind == Tok::RightBrace || piece.kind == Tok::TextEnd ||
         (piece.kind == Tok::Greater && piece.looseness == 0);
}
bool endsExpression(const Piece& piece) {
  return piece.kind == Tok::Comma || piece.kind == Tok::Semicolon ||
         piece.kind == Tok::TextMiddle || piece.kind == Tok::End || isClose(piece);
}
// The | in a pattern such as Red | Green.
bool isAlternative(const Piece& piece) { return piece.kind == Tok::Or && piece.looseness == 0; }
// After these, a bracket belongs to what is before it: a call, an index, parameters. A number is
// the place in a tuple then, as in pair.0[1].
bool endsValue(const Piece& piece) {
  return piece.kind == Tok::Identifier || piece.kind == Tok::Int || piece.kind == Tok::Float ||
         piece.kind == Tok::String || piece.kind == Tok::Fn || piece.kind == Tok::Question ||
         isClose(piece);
}

// Looser operators get larger numbers. Operators that bind alike get the same one.
int loosenessOf(BinaryOp op) {
  switch (op) {
    case BinaryOp::Or: return 10;
    case BinaryOp::And: return 9;
    case BinaryOp::Eq:
    case BinaryOp::Ne: return 8;
    case BinaryOp::Lt:
    case BinaryOp::Le:
    case BinaryOp::Gt:
    case BinaryOp::Ge: return 7;
    case BinaryOp::BitOr: return 6;
    case BinaryOp::BitXor: return 5;
    case BinaryOp::BitAnd: return 4;
    case BinaryOp::ShiftLeft:
    case BinaryOp::ShiftRight:
    case BinaryOp::ShiftRightZero: return 3;
    case BinaryOp::Add:
    case BinaryOp::Sub: return 2;
    case BinaryOp::Mul:
    case BinaryOp::Div:
    case BinaryOp::Mod: return 1;
  }
  return 0;
}

// Finds the binary operators and the choices by their place. A minus in front of a value is
// not an operator of this kind.
class Finder : public SyntaxVisitor {
 public:
  void enter(const syntax::Expr& e) override {
    std::pair place{e.loc.line, e.loc.column};
    if (const auto* binary = std::get_if<syntax::Binary>(&e.node)) {
      looseness[place] = loosenessOf(binary->op);
    }
    if (std::holds_alternative<syntax::If>(e.node)) choices.insert(place);
  }
  std::map<std::pair<int, int>, int> looseness;
  std::set<std::pair<int, int>> choices;
};

// Reads the program. Throws CompileError if it has a syntax error.
std::vector<Piece> piecesOf(const Source& source) {
  Diagnostics diagnostics;
  std::vector<Token> tokens = tokenize(source, diagnostics);
  diagnostics.throwIfAny();
  syntax::Block program = parse(tokens, diagnostics);
  diagnostics.throwIfAny();

  Finder finder;
  walk(program, finder);
  std::vector<Piece> read = addComments(source, tokens);
  std::vector<Piece> pieces;
  for (size_t i = 0; i < read.size(); ++i) {
    std::pair place{tokens[i].loc.line, tokens[i].loc.column};
    auto found = finder.looseness.find(place);
    if (found != finder.looseness.end()) read[i].looseness = found->second;
    read[i].isChoice = finder.choices.contains(place);
    // Lists of types can end together, as in Map<string, List<int>>.
    bool closesLists = read[i].kind == Tok::ShiftRight || read[i].kind == Tok::ShiftRightZero;
    if (closesLists && read[i].looseness == 0) {
      for (size_t rest = read[i].text.size(); rest > 1; --rest) {
        Piece bracket{.kind = Tok::Greater, .text = ">", .line = read[i].line};
        std::swap(bracket.comments, read[i].comments);
        pieces.push_back(std::move(bracket));
      }
      read[i].kind = Tok::Greater;
      read[i].text = ">";
    }
    pieces.push_back(std::move(read[i]));
  }
  return pieces;
}

enum class Gap { None, Space, Line, SoftLine, Hard };

class Formatter {
 public:
  explicit Formatter(std::vector<Piece> pieces) : pieces_(std::move(pieces)) {}

  std::string run() {
    Docs out;
    statements(out, Tok::End);
    closingComments(out);
    return layout(out, kWidth);
  }

 private:
  const Piece& peek(size_t ahead = 0) const {
    return pieces_[std::min(pos_ + ahead, pieces_.size() - 1)];
  }
  bool at(Tok kind) const { return peek().kind == kind; }

  // --- The two things everything is made of ---

  void token(Docs& out) {
    const Piece& piece = pieces_[pos_++];
    out.push_back({piece.text});
    comment(out, piece);
  }

  void comment(Docs& out, const Piece& piece) {
    if (!piece.lineComment.empty()) out.push_back({Doc::LineComment{piece.lineComment}});
    afterComment_ = !piece.lineComment.empty();
  }

  // Goes between two tokens. Comments around the gap turn it into a line break.
  void gap(Docs& out, Gap kind, bool keepBlank = false) {
    const Piece& next = peek();
    if (kind == Gap::Hard || afterComment_ || !next.comments.empty()) {
      for (const Comment& comment : next.comments) {
        out.push_back(hardLine(keepBlank && comment.blankBefore));
        out.push_back({comment.text});
      }
      out.push_back(hardLine(keepBlank && next.blankBefore));
    } else if (kind == Gap::Space) {
      out.push_back({std::string(" ")});
    } else if (kind != Gap::None) {
      out.push_back({Doc::Line{.space = kind == Gap::Line, .hard = false}});
    }
    afterComment_ = false;
  }

  static Doc hardLine(bool blank) { return {Doc::Line{.space = false, .hard = true, .blank = blank}}; }

  // The comments before a closing bracket belong to the lines above it, so they are
  // printed there and not by the gap before the bracket.
  void closingComments(Docs& out) {
    std::vector<Comment> comments = std::move(pieces_[pos_].comments);
    pieces_[pos_].comments.clear();
    for (const Comment& comment : comments) {
      out.push_back(hardLine(comment.blankBefore));
      out.push_back({comment.text});
      afterComment_ = true;
    }
  }

  // --- Statements ---

  void statements(Docs& out, Tok close) {
    // An empty line at the start says nothing.
    Piece& first = pieces_[pos_];
    (first.comments.empty() ? first.blankBefore : first.comments[0].blankBefore) = false;
    while (!at(close) && !at(Tok::End)) {
      gap(out, Gap::Hard, /*keepBlank=*/true);
      statement(out);
    }
  }

  // Whether the statement ends with a block and not with a semicolon.
  bool startsBlockStatement() const {
    switch (peek().kind) {
      case Tok::If:
      case Tok::While:
      case Tok::For:
      case Tok::Match:
      case Tok::Struct:
      case Tok::Enum:
      case Tok::Impl:
      case Tok::Interface:
      case Tok::LeftBrace: return true;
      case Tok::Fn: return peek(1).kind == Tok::Identifier;
      default: return false;
    }
  }

  void statement(Docs& out) {
    size_t before = pos_;
    Docs parts;
    if (startsBlockStatement()) {
      blockStatement(parts);
    } else {
      bool isImport = at(Tok::Import);
      expression(parts);
      if (isImport && at(Tok::LeftBrace)) {  // the names that it brings in
        gap(parts, Gap::Space);
        list(parts);
      }
      if (at(Tok::Semicolon)) {
        gap(parts, Gap::None);
        token(parts);
      }
    }
    if (pos_ == before) token(parts);  // nothing the formatter knows
    out.push_back(group(std::move(parts)));
  }

  void blockStatement(Docs& out) {
    Tok kind = peek().kind;
    // What is in the braces: a list, or statements?
    bool isList = kind == Tok::Struct || kind == Tok::Enum || kind == Tok::Match;
    // The block after `fn f() -> fn() -> int` belongs to f. It does not make the
    // return type a function value.
    bool lambdas = kind != Tok::Fn;
    bool isCondition = lambdas && !isList && kind != Tok::Impl && kind != Tok::Interface;
    bool oneLine = !isList && chainFitsOneLine();
    if (kind == Tok::Impl) {
      token(out);
      if (at(Tok::Less)) {  // the type parameters
        gap(out, Gap::None);
        list(out);
      }
      gap(out, Gap::Space);
    }
    while (true) {
      if (!at(Tok::LeftBrace)) {
        Docs header;
        if (at(Tok::Else)) {
          token(header);
          if (!at(Tok::LeftBrace)) gap(header, Gap::Space);
        }
        if (at(Tok::Match) || at(Tok::If)) {
          token(header);  // or else the braces would belong to the expression
          gap(header, Gap::Space);
        }
        expression(header, lambdas);
        while (at(Tok::Comma)) {  // for i, x in items
          token(header);
          gap(header, Gap::Space);
          expression(header);
        }
        // Twice, so that a long condition does not look like the body.
        if (isCondition) header = {indent({indent(std::move(header))})};
        out.push_back(group(std::move(header)));
        if (at(Tok::Semicolon)) {  // a function of an interface
          gap(out, Gap::None);
          token(out);
          return;
        }
        gap(out, Gap::Space);
      }
      isList ? list(out) : block(out, oneLine);
      if (!at(Tok::Else)) return;
      gap(out, Gap::Space);
    }
  }

  // --- Blocks ---

  // A block may stay on one line if it was written that way and holds at most one
  // simple statement, and a value.
  bool blockFitsOneLine(size_t open) const {
    int depth = 0;
    int semicolons = 0;
    for (size_t i = open; i < pieces_.size(); ++i) {
      const Piece& piece = pieces_[i];
      if (piece.line != pieces_[open].line || (i > open && !piece.comments.empty())) return false;
      if (i > open && piece.kind == Tok::LeftBrace && !blockFitsOneLine(i)) return false;
      if (isOpen(piece)) ++depth;
      if (isClose(piece) && --depth == 0) return semicolons <= 1;
      if (depth != 1) continue;
      if (piece.kind == Tok::Semicolon) ++semicolons;
      Tok kind = piece.kind;
      // An `if` inside of a statement is a value, as in return if a { 1 } else { 2 };
      Tok before = pieces_[i - 1].kind;
      bool startsStatement = i == open + 1 || before == Tok::Semicolon || before == Tok::RightBrace;
      bool isFunction = kind == Tok::Fn && pieces_[i + 1].kind == Tok::Identifier && hasBody(i);
      if (kind == Tok::If && startsStatement) return false;
      if (kind == Tok::While || kind == Tok::For || isFunction) return false;
    }
    return false;
  }

  // The same for all blocks of an if with its else branches: one long block opens
  // all of them.
  bool chainFitsOneLine() const {
    int depth = 0;
    for (size_t i = pos_; i < pieces_.size(); ++i) {
      const Piece& piece = pieces_[i];
      if (piece.kind == Tok::LeftBrace && depth == 0 && !blockFitsOneLine(i)) return false;
      if (depth == 0 && i > pos_ && !piece.comments.empty()) return false;
      if (!piece.lineComment.empty() && piece.kind != Tok::RightBrace) return false;
      if (isOpen(piece)) ++depth;
      if (isClose(piece) && --depth == 0 && piece.kind == Tok::RightBrace &&
          pieces_[std::min(i + 1, pieces_.size() - 1)].kind != Tok::Else) {
        return true;
      }
    }
    return false;
  }

  void block(Docs& out, bool oneLine) {
    token(out);
    if (at(Tok::RightBrace) && peek().comments.empty() && !afterComment_) {
      token(out);
      return;
    }
    Docs body;
    if (oneLine) {
      while (!at(Tok::RightBrace)) {
        gap(body, Gap::Line);
        statement(body);
      }
    } else {
      statements(body, Tok::RightBrace);
      closingComments(body);
    }
    out.push_back(indent(std::move(body)));
    gap(out, oneLine ? Gap::Line : Gap::Hard);
    if (at(Tok::RightBrace)) token(out);
  }

  // --- Lists in brackets ---

  // Prints a bracket and everything up to its partner. The items go on one line if
  // they fit, and otherwise on one line each.
  void list(Docs& out) {
    Tok open = peek().kind;
    bool braces = open == Tok::LeftBrace;
    bool types = open == Tok::Less;
    // Breaking the line after the bracket of an array or a struct asks for one line
    // per item, also when they would fit on one.
    bool spread = open != Tok::LeftParen && !types && peek(1).line > peek().line;
    // A long function value can only hang at the end of a call, f(a, fn() {
    spread |= hasLongBlockBeforeLastItem();
    bool numbers = onlyNumbers();
    Docs parts;
    token(parts);
    if (isClose(peek()) && peek().comments.empty() && !afterComment_) {
      token(parts);
      out.push_back(group(std::move(parts)));
      return;
    }
    Docs items;
    Gap edge = spread ? Gap::Hard : types ? Gap::None : braces ? Gap::Line : Gap::SoftLine;
    bool empty = isClose(peek());  // there may still be comments
    if (!empty) gap(items, edge);
    bool commas = braces;
    bool afterBlock = false;  // the last item is the arm of a match with a block
    while (!isClose(peek()) && !at(Tok::End)) {
      size_t before = pos_;
      Docs item;
      afterBlock = expression(item) == Ending::Arm;
      items.push_back(group(std::move(item)));
      if (!at(Tok::Comma) && !at(Tok::Semicolon)) {
        if (pos_ == before) token(items);  // nothing the formatter knows
        if (afterBlock && !isClose(peek())) gap(items, Gap::Line);
        continue;
      }
      commas |= at(Tok::Comma);
      if (at(Tok::Comma) && isClose(peek(1))) {
        // The last comma is there only when every item has its own line. Its comments
        // stay in any case.
        auto& moved = pieces_[pos_].comments;
        auto& behind = pieces_[pos_ + 1].comments;
        behind.insert(behind.begin(), moved.begin(), moved.end());
        comment(items, pieces_[pos_++]);
        break;
      }
      gap(items, Gap::None);
      token(items);
      if (numbers) {
        // As many per line as fit: each number decides for itself.
        Docs next;
        gap(next, Gap::Line);
        token(next);
        if (at(Tok::Comma)) next.push_back({std::string()});
        items.push_back(group(std::move(next)));
      } else {
        gap(items, types ? Gap::Space : Gap::Line);
      }
    }
    if (commas && !empty && !types && !afterBlock) items.push_back({Doc::IfBroken{","}});
    closingComments(items);
    parts.push_back(indent(std::move(items)));
    gap(parts, edge);
    token(parts);
    out.push_back(group(std::move(parts)));
  }

  bool hasLongBlockBeforeLastItem() const {
    int depth = 0;
    bool longBlock = false;
    for (size_t i = pos_; i < pieces_.size(); ++i) {
      const Piece& piece = pieces_[i];
      if (depth == 1 && piece.kind == Tok::LeftBrace) longBlock |= !blockFitsOneLine(i);
      if (isOpen(piece)) ++depth;
      if (isClose(piece) && --depth == 0) return false;
      if (depth == 1 && piece.kind == Tok::Comma && longBlock) return !isClose(pieces_[i + 1]);
    }
    return false;
  }

  bool onlyNumbers() const {
    if (!at(Tok::LeftBracket)) return false;
    for (size_t i = pos_ + 1; i < pieces_.size(); ++i) {
      const Piece& piece = pieces_[i];
      if (piece.kind == Tok::RightBracket) return i > pos_ + 20;
      bool allowed = piece.kind == Tok::Int || piece.kind == Tok::Float || piece.kind == Tok::Comma;
      if (!allowed || !piece.comments.empty() || !piece.lineComment.empty()) return false;
    }
    return false;
  }

  // --- Everything between them ---

  enum class Ending { Token, Arm };
  static constexpr size_t kNoEnd = std::numeric_limits<size_t>::max();

  // Prints tokens up to a comma, a semicolon, a closing bracket or the block of the
  // statement. The arm of a match also ends after its block, where no comma is needed.
  // A line that is too long breaks before the operators that bind loosest. Tokens from
  // `end` on are left for the caller.
  Ending expression(Docs& out, bool lambdas = true, size_t end = kNoEnd) {
    int loosest = loosestOperator();
    Docs rest;
    Docs* target = &out;
    const Piece* before = nullptr;
    bool beforeIsPrefix = false;
    // Whether the next brace belongs to the expression, as in a function value.
    bool lambda = false;
    int matches = 0;
    Ending ending = Ending::Token;
    while (pos_ < end && !endsExpression(peek()) && ending == Ending::Token) {
      Tok kind = peek().kind;
      if (kind == Tok::LeftBrace && !lambda && matches == 0) break;
      int looseness = peek().looseness;
      bool breaks = looseness > 0 && looseness == loosest;
      if (before) {
        gap(*target, breaks ? Gap::Line : spacing(*before, beforeIsPrefix, peek()));
      }
      bool startsPattern = end == kNoEnd && (!before || before->kind == Tok::Let);
      if (size_t stop = startsPattern ? alternativesEnd() : pos_; stop > pos_) {
        alternatives(*target, stop);
        before = &pieces_[pos_ - 1];
        continue;
      }
      if (breaks && target == &out) {
        // Everything after the first break is indented.
        rest.push_back(std::move(out.back()));
        out.pop_back();
        target = &rest;
      }
      if (kind == Tok::Fn && lambdas) lambda = hasBody(pos_);
      if (kind == Tok::Match) ++matches;
      if (kind == Tok::Else && before) lambda = true;  // let P = e else { ... };
      if (kind == Tok::FatArrow && peek(1).kind == Tok::LeftBrace) lambda = true;
      beforeIsPrefix = kind == Tok::Bang || kind == Tok::Tilde ||
                       (kind == Tok::Minus && looseness == 0);
      if (peek().isChoice) {
        Docs choice;
        blockStatement(choice);
        target->push_back(group(std::move(choice)));
      } else if (kind == Tok::LeftBrace && matches > 0) {
        --matches;
        list(*target);
      } else if (kind == Tok::LeftBrace) {
        Docs body;
        block(body, blockFitsOneLine(pos_));
        target->push_back(group(std::move(body)));
        lambda = false;
        if (before && before->kind == Tok::FatArrow) ending = Ending::Arm;
      } else if (kind == Tok::TextStart) {
        text(*target);
      } else if (isOpen(peek())) {
        list(*target);
      } else {
        token(*target);
      }
      before = &pieces_[pos_ - 1];
    }
    if (!rest.empty()) out.push_back(indent(std::move(rest)));
    return ending;
  }

  // The end of a pattern with alternatives that starts here, or this place if none does.
  size_t alternativesEnd() const {
    bool found = false;
    int depth = 0;
    for (size_t i = pos_; i < pieces_.size(); ++i) {
      const Piece& piece = pieces_[i];
      bool isGuard = piece.kind == Tok::If && !piece.isChoice;
      bool isEnd = endsExpression(piece) || isGuard || piece.kind == Tok::FatArrow ||
                   piece.kind == Tok::Equal || piece.kind == Tok::LeftBrace;
      if (depth == 0 && isEnd) return found ? i : pos_;
      if (isOpen(piece)) ++depth;
      if (isClose(piece)) --depth;
      found |= depth == 0 && isAlternative(piece);
    }
    return pos_;
  }

  // Prints a | b | c, as many of them on a line as fit.
  void alternatives(Docs& out, size_t end) {
    Docs rest;
    while (pos_ < end) {
      size_t next = isAlternative(peek()) ? pos_ + 1 : pos_;
      for (int depth = 0; next < end && (depth > 0 || !isAlternative(pieces_[next])); ++next) {
        if (isOpen(pieces_[next])) ++depth;
        if (isClose(pieces_[next])) --depth;
      }
      if (!isAlternative(peek())) {
        expression(out, false, next);
        continue;
      }
      Docs one;
      gap(one, Gap::Line);
      token(one);
      gap(one, Gap::Space);
      expression(one, false, next);
      rest.push_back(group(std::move(one)));
    }
    out.push_back(indent(std::move(rest)));
  }

  // Prints f"{a} and {b}". Its values stay on one line, because a break inside the
  // quotes would look like a part of the text.
  void text(Docs& out) {
    std::string flat = peek().text;
    while (pieces_[pos_].kind != Tok::TextEnd) {
      ++pos_;
      Docs value;
      expression(value);
      std::string printed = layout({group(std::move(value))}, std::numeric_limits<int>::max());
      flat += printed.substr(0, printed.find_last_not_of('\n') + 1) + peek().text;
    }
    out.push_back({std::move(flat)});
    comment(out, pieces_[pos_++]);
  }

  int loosestOperator() const {
    int loosest = 0;
    int depth = 0;
    for (size_t i = pos_; i < pieces_.size(); ++i) {
      // What comes after an `if` is a part of it.
      if (depth == 0 && (endsExpression(pieces_[i]) || pieces_[i].isChoice)) break;
      if (isOpen(pieces_[i])) ++depth;
      if (isClose(pieces_[i])) --depth;
      if (depth == 0) loosest = std::max(loosest, pieces_[i].looseness);
    }
    return loosest;
  }

  // Tells a function from a function type, or from one that an interface asks for.
  bool hasBody(size_t fn) const {
    int depth = 0;
    for (size_t i = fn; i < pieces_.size(); ++i) {
      Tok kind = pieces_[i].kind;
      if (kind == Tok::LeftBrace && depth == 0) return true;
      if (isOpen(pieces_[i])) ++depth;
      if (isClose(pieces_[i]) && depth-- == 0) return false;
      bool ends = kind == Tok::Comma || kind == Tok::Semicolon || kind == Tok::Equal;
      if (depth == 0 && ends) return false;
    }
    return false;
  }

  static Gap spacing(const Piece& before, bool beforeIsPrefix, const Piece& next) {
    if (beforeIsPrefix || before.kind == Tok::Dot || before.kind == Tok::DotDot) return Gap::None;
    if (next.kind == Tok::Dot || next.kind == Tok::DotDot || next.kind == Tok::Colon ||
        next.kind == Tok::Question || (next.kind == Tok::Less && isOpen(next))) {
      return Gap::None;
    }
    bool isBracket = isOpen(next) && next.kind != Tok::LeftBrace && next.kind != Tok::TextStart;
    if (isBracket && endsValue(before)) return Gap::None;
    return Gap::Space;
  }

  std::vector<Piece> pieces_;
  size_t pos_ = 0;
  bool afterComment_ = false;  // the token just printed has a comment behind it
};

// What the formatter must not change: the tokens, except for a comma before a closing
// bracket, and the comments.
std::string essence(const std::vector<Piece>& pieces) {
  std::string out;
  std::string comments;
  for (size_t i = 0; i < pieces.size(); ++i) {
    for (const Comment& comment : pieces[i].comments) comments += comment.text + "\n";
    bool lastComma = pieces[i].kind == Tok::Comma && isClose(pieces[i + 1]) &&
                     !isOpen(pieces[i - 1]);
    if (!lastComma) out += pieces[i].text + "\n";
    if (!pieces[i].lineComment.empty()) comments += pieces[i].lineComment + "\n";
  }
  return out + comments;
}

}  // namespace

std::string format(const Source& source) {
  std::vector<Piece> pieces = piecesOf(source);
  std::string before = essence(pieces);
  Source result{source.name, ""};
  // A block that did not fit on its line has lines of its own afterwards, and those lay out
  // better around it. So the second round can still change something, and the third one
  // makes sure that nothing is left to do.
  for (int round = 0; round < 3; ++round) {
    std::string text = Formatter(std::move(pieces)).run();
    if (text == result.text) break;
    result.text = std::move(text);
    std::string after;
    try {
      pieces = piecesOf(result);
      after = essence(pieces);
    } catch (const CompileError& error) {
      after = error.what();
    }
    if (before == after) continue;
    size_t at = std::ranges::mismatch(before, after).in1 - before.begin();
    throw std::logic_error(std::format("the formatter would have changed {} in front of: {}", source.name,
                                       before.substr(at, 40)));
  }
  return result.text;
}

}  // namespace loonie
