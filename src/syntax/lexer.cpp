#include "syntax/lexer.h"

#include <algorithm>
#include <format>
#include <optional>

namespace loonie {
namespace {

constexpr std::string_view kTokenText[] = {
#define X(name, text) text,
    LOONIE_TOKENS(X)
#undef X
};
constexpr int kTokenCount = std::size(kTokenText);

// ASCII only on purpose: the <cctype> versions depend on the locale and are
// undefined for negative chars.
bool isDigit(char c) { return c >= '0' && c <= '9'; }
bool isHexDigit(char c) {
  return isDigit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}
bool isLetter(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_'; }

class Lexer {
 public:
  Lexer(const Source& source, Diagnostics& diagnostics)
      : text_(source.text), file_(source.file), diagnostics_(diagnostics) {}

  std::vector<Token> run() {
    std::vector<Token> tokens;
    while (true) {
      skipBlanks();
      start_ = pos_;
      std::optional<Token> token = next();
      if (!token) continue;  // an error, already reported
      tokens.push_back(*token);
      if (token->kind == Tok::End) return tokens;
    }
  }

 private:
  char peek(size_t ahead = 0) const {
    return pos_ + ahead < text_.size() ? text_[pos_ + ahead] : '\0';
  }

  Loc here() const {
    int column = static_cast<int>(start_ - lineStart_) + 1;
    return {line_, column, static_cast<int>(pos_ - start_), file_};
  }

  Token make(Tok kind) const { return {kind, text_.substr(start_, pos_ - start_), here()}; }

  void skipBlanks() {
    while (pos_ < text_.size()) {
      char c = text_[pos_];
      if (c == '/' && peek(1) == '/') {
        while (pos_ < text_.size() && text_[pos_] != '\n') ++pos_;
      } else if (c == '\n') {
        ++pos_;
        ++line_;
        lineStart_ = pos_;
      } else if (c == ' ' || c == '\t' || c == '\r') {
        ++pos_;
      } else {
        return;
      }
    }
  }

  std::optional<Token> next() {
    if (pos_ >= text_.size()) return make(Tok::End);
    char c = peek();
    if (c == 'f' && peek(1) == '"') {
      pos_ += 2;
      return text(Tok::String, Tok::TextStart);
    }
    if (isLetter(c)) return word();
    if (isDigit(c)) return number();
    if (c == '"') return string();
    if (c == '`') return rawString();
    if (c == '\'') return character();
    if (!holes_.empty()) {
      if (c == '{') ++holes_.back();
      if (c == '}' && holes_.back()-- == 0) {
        holes_.pop_back();
        ++pos_;
        return text(Tok::TextEnd, Tok::TextMiddle);
      }
    }
    return symbol();
  }

  Token word() {
    while (isLetter(peek()) || isDigit(peek())) ++pos_;
    std::string_view text = text_.substr(start_, pos_ - start_);
    for (int i = 0; i < kTokenCount; ++i) {
      if (kTokenText[i] == text) return make(static_cast<Tok>(i));
    }
    return make(Tok::Identifier);
  }

  Token number() {
    if (peek() == '0' && (peek(1) == 'x' || peek(1) == 'b')) {
      pos_ += 2;
      digits(isHexDigit);  // the parser rejects a 7 in 0b17
      return make(Tok::Int);
    }
    bool isFloat = false;
    digits(isDigit);
    // In pair.0.1 the numbers are two items and not one float, but 0..1.5 is a range.
    bool isItem = start_ > 0 && text_[start_ - 1] == '.' &&
                  !(start_ > 1 && text_[start_ - 2] == '.');
    if (isItem) return make(Tok::Int);
    // "1.5" is a float, but "0..n" is an int followed by the range operator.
    if (peek() == '.' && isDigit(peek(1))) {
      isFloat = true;
      ++pos_;
      digits(isDigit);
    }
    if (peek() == 'e' || peek() == 'E') {
      size_t sign = (peek(1) == '+' || peek(1) == '-') ? 1 : 0;
      if (isDigit(peek(1 + sign))) {
        isFloat = true;
        pos_ += 1 + sign;
        digits(isDigit);
      }
    }
    return make(isFloat ? Tok::Float : Tok::Int);
  }

  // Digits may have a '_' between them, as in 1_000_000.
  void digits(bool (*isPart)(char)) {
    while (isPart(peek()) || (peek() == '_' && isPart(peek(1)))) ++pos_;
  }

  bool atLineEnd() const { return pos_ >= text_.size() || peek() == '\n'; }

  // Steps over one character of a literal, or over an escape such as \". The
  // parser decodes the escapes.
  void skipCharacter() {
    bool isEscape = peek() == '\\' && pos_ + 1 < text_.size() && peek(1) != '\n';
    pos_ += isEscape ? 2 : 1;
  }

  std::optional<Token> string() {
    ++pos_;
    while (peek() != '"') {
      if (atLineEnd()) return unclosed();
      skipCharacter();
    }
    ++pos_;
    return make(Tok::String);
  }

  // `...` can go over several lines, and a backslash has no meaning in it.
  std::optional<Token> rawString() {
    size_t end = text_.find('`', pos_ + 1);
    pos_ = std::min(end, text_.size());
    Token token = make(Tok::String);
    // Errors show only the first of the lines.
    token.loc.length = static_cast<int>(std::min(token.text.find('\n'), token.text.size()));
    if (end == std::string_view::npos) {
      diagnostics_.add({Code::UnclosedString, token.loc, "this string has no closing '`'"});
      return std::nullopt;
    }
    ++pos_;
    token.text = text_.substr(start_, pos_ - start_);
    for (size_t i = start_; i < pos_; ++i) {
      if (text_[i] != '\n') continue;
      ++line_;
      lineStart_ = i + 1;
    }
    return token;
  }

  std::optional<Token> unclosed() {
    diagnostics_.add({Code::UnclosedString, here(), "this string has no closing '\"'"});
    holes_.clear();  // or else the next '}' would seem to go on with a string
    return std::nullopt;
  }

  // A piece of an f"..." literal: up to the closing quote, or up to a '{' where an
  // expression starts. Doubled braces stand for themselves.
  std::optional<Token> text(Tok atQuote, Tok atBrace) {
    while (peek() != '"') {
      if (atLineEnd()) return unclosed();
      if ((peek() == '{' || peek() == '}') && peek(1) == peek()) {
        pos_ += 2;
      } else if (peek() == '{') {
        ++pos_;
        holes_.push_back(0);
        return make(atBrace);
      } else {
        skipCharacter();
      }
    }
    ++pos_;
    return make(atQuote);
  }

  std::optional<Token> character() {
    ++pos_;
    while (peek() != '\'') {
      if (atLineEnd()) {
        diagnostics_.add({Code::BadCharLiteral, here(), "this character has no closing \"'\""});
        return std::nullopt;
      }
      skipCharacter();
    }
    ++pos_;
    return make(Tok::Char);
  }

  // The table lists longer symbols before their prefixes, so the first match
  // is the longest one.
  std::optional<Token> symbol() {
    for (int i = static_cast<int>(Tok::LeftParen); i < kTokenCount; ++i) {
      if (text_.substr(pos_).starts_with(kTokenText[i])) {
        pos_ += kTokenText[i].size();
        return make(static_cast<Tok>(i));
      }
    }
    unsigned char first = static_cast<unsigned char>(text_[pos_++]);
    // A character outside of ASCII is one byte and then some that start with the
    // bits 10. Report all of them together.
    while ((peek() & 0xc0) == 0x80) ++pos_;
    bool isPrintable = (first >= 0x20 && first <= 0x7e) || pos_ - start_ > 1;
    std::string message = isPrintable
                              ? std::format("unexpected character '{}'", make(Tok::End).text)
                              : std::format("unexpected byte 0x{:02x}", first);
    diagnostics_.add({Code::UnexpectedCharacter, here(), std::move(message)});
    return std::nullopt;
  }

  std::string_view text_;
  int file_;
  Diagnostics& diagnostics_;
  size_t pos_ = 0;
  size_t start_ = 0;      // first character of the current token
  size_t lineStart_ = 0;  // first character of the current line
  int line_ = 1;
  // One entry for each f"{...}" around this point: the '{' that are open in it.
  std::vector<int> holes_;
};

}  // namespace

std::string describe(Tok kind) {
  switch (kind) {
    case Tok::End: return "end of file";
    case Tok::Identifier: return "a name";
    case Tok::Int:
    case Tok::Float: return "a number";
    case Tok::String:
    case Tok::TextStart:
    case Tok::TextMiddle:
    case Tok::TextEnd: return "a string";
    case Tok::Char: return "a character";
    default: return std::format("'{}'", kTokenText[static_cast<int>(kind)]);
  }
}

Tok symbolNamed(std::string_view text) {
  for (int i = static_cast<int>(Tok::LeftParen); i < kTokenCount; ++i) {
    if (kTokenText[i] == text) return static_cast<Tok>(i);
  }
  return Tok::End;
}

std::vector<Token> tokenize(const Source& source, Diagnostics& diagnostics) {
  return Lexer(source, diagnostics).run();
}

}  // namespace loonie
