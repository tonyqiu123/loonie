// Lexer: turns source text into a flat list of tokens.
#pragma once

#include <string_view>
#include <vector>

#include "diagnostics.h"
#include "source.h"

namespace loonie {

// Every token kind and how it is written. Keywords are the entries whose text
// starts with a letter, so adding a keyword means adding one line here. A symbol
// comes before every symbol that it starts with, such as "<<=" before "<<".
//
// f"a {x} b {y} c" is five tokens: TextStart `f"a {`, x, TextMiddle `} b {`, y and
// TextEnd `} c"`.
#define LOONIE_TOKENS(X)         \
  X(End, "")                     \
  X(Identifier, "")              \
  X(Int, "")                     \
  X(Float, "")                   \
  X(String, "")                  \
  X(Char, "")                    \
  X(TextStart, "")               \
  X(TextMiddle, "")              \
  X(TextEnd, "")                 \
  X(Import, "import")            \
  X(Let, "let")                  \
  X(Const, "const")              \
  X(Fn, "fn")                    \
  X(Extern, "extern")            \
  X(Struct, "struct")            \
  X(Enum, "enum")                \
  X(Impl, "impl")                \
  X(Interface, "interface")      \
  X(Match, "match")              \
  X(If, "if")                    \
  X(Else, "else")                \
  X(While, "while")              \
  X(For, "for")                  \
  X(In, "in")                    \
  X(Break, "break")              \
  X(Continue, "continue")        \
  X(Return, "return")            \
  X(True, "true")                \
  X(False, "false")              \
  X(Nil, "nil")                  \
  X(LeftParen, "(")              \
  X(RightParen, ")")             \
  X(LeftBracket, "[")            \
  X(RightBracket, "]")           \
  X(LeftBrace, "{")              \
  X(RightBrace, "}")             \
  X(Comma, ",")                  \
  X(Colon, ":")                  \
  X(Semicolon, ";")              \
  X(DotDot, "..")                \
  X(Dot, ".")                    \
  X(Arrow, "->")                 \
  X(FatArrow, "=>")              \
  X(PlusEqual, "+=")             \
  X(MinusEqual, "-=")            \
  X(StarEqual, "*=")             \
  X(SlashEqual, "/=")            \
  X(PercentEqual, "%=")          \
  X(ShiftLeftEqual, "<<=")       \
  X(ShiftRightZeroEqual, ">>>=") \
  X(ShiftRightEqual, ">>=")      \
  X(AndAnd, "&&")                \
  X(OrOr, "||")                  \
  X(AndEqual, "&=")              \
  X(OrEqual, "|=")               \
  X(CaretEqual, "^=")            \
  X(Plus, "+")                   \
  X(Minus, "-")                  \
  X(Star, "*")                   \
  X(Slash, "/")                  \
  X(Percent, "%")                \
  X(EqualEqual, "==")            \
  X(BangEqual, "!=")             \
  X(ShiftLeft, "<<")             \
  X(ShiftRightZero, ">>>")       \
  X(ShiftRight, ">>")            \
  X(LessEqual, "<=")             \
  X(GreaterEqual, ">=")          \
  X(Less, "<")                   \
  X(Greater, ">")                \
  X(And, "&")                    \
  X(Or, "|")                     \
  X(Caret, "^")                  \
  X(Tilde, "~")                  \
  X(Question, "?")               \
  X(Equal, "=")                  \
  X(Bang, "!")

enum class Tok {
#define X(name, text) name,
  LOONIE_TOKENS(X)
#undef X
};

struct Token {
  Tok kind;
  std::string_view text;  // points into Source::text
  Loc loc;
};

// The name of a token kind for error messages, such as "';'" or "a number".
std::string describe(Tok kind);

// The symbol that is written like this, or Tok::End if there is none.
Tok symbolNamed(std::string_view text);

// Always ends with a Tok::End token. After an error it goes on with the next
// character. The tokens point into the source, so passing a temporary one is not
// allowed.
std::vector<Token> tokenize(const Source& source, Diagnostics& diagnostics);
std::vector<Token> tokenize(Source&&, Diagnostics&) = delete;

}  // namespace loonie
