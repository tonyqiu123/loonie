#include "syntax/lexer.h"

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
bool isLetter(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_'; }

class Lexer {
 public:
  Lexer(std::string_view text, Diagnostics& diagnostics)
      : text_(text), diagnostics_(diagnostics) {}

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
    return {line_, static_cast<int>(start_ - lineStart_) + 1, static_cast<int>(pos_ - start_)};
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
    if (isLetter(c)) return word();
    if (isDigit(c)) return number();
    if (c == '"') return string();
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
    bool isFloat = false;
    while (isDigit(peek())) ++pos_;
    // "1.5" is a float, but "0..n" is an int followed by the range operator.
    if (peek() == '.' && isDigit(peek(1))) {
      isFloat = true;
      ++pos_;
      while (isDigit(peek())) ++pos_;
    }
    if (peek() == 'e' || peek() == 'E') {
      size_t sign = (peek(1) == '+' || peek(1) == '-') ? 1 : 0;
      if (isDigit(peek(1 + sign))) {
        isFloat = true;
        pos_ += 1 + sign;
        while (isDigit(peek())) ++pos_;
      }
    }
    return make(isFloat ? Tok::Float : Tok::Int);
  }

  // Finds the end of the literal. The parser decodes the escapes.
  std::optional<Token> string() {
    ++pos_;
    while (peek() != '"') {
      if (pos_ >= text_.size() || peek() == '\n') {
        diagnostics_.add({Code::UnclosedString, here(), "this string has no closing '\"'"});
        return std::nullopt;
      }
      pos_ += (peek() == '\\' && pos_ + 1 < text_.size() && peek(1) != '\n') ? 2 : 1;
    }
    ++pos_;
    return make(Tok::String);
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
  Diagnostics& diagnostics_;
  size_t pos_ = 0;
  size_t start_ = 0;      // first character of the current token
  size_t lineStart_ = 0;  // first character of the current line
  int line_ = 1;
};

}  // namespace

std::string describe(Tok kind) {
  switch (kind) {
    case Tok::End: return "end of file";
    case Tok::Identifier: return "a name";
    case Tok::Int:
    case Tok::Float: return "a number";
    case Tok::String: return "a string";
    default: return std::format("'{}'", kTokenText[static_cast<int>(kind)]);
  }
}

std::vector<Token> tokenize(const Source& source, Diagnostics& diagnostics) {
  return Lexer(source.text, diagnostics).run();
}

}  // namespace loonie
