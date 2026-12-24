#include "syntax/lexer.h"
#include "test.h"

using namespace loonie;

namespace {

struct Lexed {
  explicit Lexed(const std::string& code)
      : source{"test", code}, tokens(tokenize(source, diagnostics)) {}

  Source source;
  Diagnostics diagnostics;
  std::vector<Token> tokens;
};

// All token texts, separated by spaces.
std::string texts(const std::string& code) {
  std::string out;
  for (const Token& token : Lexed(code).tokens) {
    if (token.kind != Tok::End) out += (out.empty() ? "" : " ") + std::string(token.text);
  }
  return out;
}

std::string errorOf(const std::string& code) {
  auto errors = Lexed(code).diagnostics.take();
  return errors.empty() ? "no error" : errors[0].message;
}

}  // namespace

TEST(lexer_splits_symbols_greedily) {
  CHECK_EQ(texts("a<=b<c==d=e->f-g..h.i&&!j!=k"),
           "a <= b < c == d = e -> f - g .. h . i && ! j != k");
}

TEST(lexer_tells_keywords_from_names) {
  Lexed lexed("let letter iff if");
  const auto& tokens = lexed.tokens;
  CHECK(tokens[0].kind == Tok::Let);
  CHECK(tokens[1].kind == Tok::Identifier);
  CHECK(tokens[2].kind == Tok::Identifier);
  CHECK(tokens[3].kind == Tok::If);
}

TEST(lexer_tells_floats_from_ranges) {
  Lexed lexed("1.5 0..9 2e3 4e");
  const auto& tokens = lexed.tokens;
  CHECK(tokens[0].kind == Tok::Float);
  CHECK(tokens[1].kind == Tok::Int);
  CHECK(tokens[2].kind == Tok::DotDot);
  CHECK(tokens[3].kind == Tok::Int);
  CHECK(tokens[4].kind == Tok::Float);
  CHECK(tokens[5].kind == Tok::Int);  // "4e" is 4 followed by the name e
  CHECK(tokens[6].kind == Tok::Identifier);
}

TEST(lexer_tracks_positions) {
  Lexed lexed("a // note\n  bcd\n");
  const auto& tokens = lexed.tokens;
  CHECK_EQ(tokens[1].loc.line, 2);
  CHECK_EQ(tokens[1].loc.column, 3);
  CHECK_EQ(tokens[1].loc.length, 3);
  CHECK(tokens[2].kind == Tok::End);
}

TEST(lexer_keeps_escaped_quotes_inside_strings) {
  CHECK_EQ(texts(R"("a\"b" c)"), R"("a\"b" c)");
  CHECK_EQ(errorOf("\"abc"), "this string has no closing '\"'");
  CHECK_EQ(errorOf("\"abc\\"), "this string has no closing '\"'");
  CHECK_EQ(errorOf("\"a\nb\""), "this string has no closing '\"'");
}

TEST(lexer_rejects_unknown_characters) {
  CHECK_EQ(errorOf("a $ b"), "unexpected character '$'");
  CHECK_EQ(errorOf(std::string("a\0b", 3)), "unexpected byte 0x00");
}

TEST(lexer_splits_interpolated_strings) {
  Lexed lexed(R"(f"a {x + {1}} b {"}"} c" f"none" f"{f"{y}"}")");
  std::vector<Tok> expected = {
      Tok::TextStart, Tok::Identifier, Tok::Plus,       Tok::LeftBrace, Tok::Int,
      Tok::RightBrace, Tok::TextMiddle, Tok::String,    Tok::TextEnd,   Tok::String,
      Tok::TextStart, Tok::TextStart,  Tok::Identifier, Tok::TextEnd,   Tok::TextEnd,
      Tok::End};
  std::vector<Tok> kinds;
  for (const Token& token : lexed.tokens) kinds.push_back(token.kind);
  CHECK(kinds == expected);
  CHECK(lexed.diagnostics.empty());
}

TEST(lexer_takes_the_longest_symbol) {
  CHECK_EQ(texts("a>>>=b>>>c>>=d>>e>=f"), "a >>>= b >>> c >>= d >> e >= f");
  CHECK_EQ(texts("a&&b&=c&d||e|=f|g"), "a && b &= c & d || e |= f | g");
  CHECK_EQ(texts("g^=h^i<<=j<<k"), "g ^= h ^ i <<= j << k");
}

TEST(lexer_reads_numbers) {
  CHECK_EQ(texts("1_000 1__0 0xfF_f 0b1_0 1_0.5_0e1_0 1..2 1._5"),
           "1_000 1 __0 0xfF_f 0b1_0 1_0.5_0e1_0 1 .. 2 1 . _5");
}

TEST(lexer_goes_on_after_an_error) {
  CHECK_EQ(texts("a $ b \"open\nc"), "a b c");
  Lexed lexed("a $ b # c");
  CHECK_EQ(lexed.diagnostics.take().size(), 2u);
}

TEST(lexer_takes_a_character_outside_of_ascii_as_one) {
  Lexed lexed("caf\u00e9 = 1");
  auto errors = lexed.diagnostics.take();
  CHECK_EQ(errors.size(), 1u);
  CHECK_EQ(errors[0].message, "unexpected character '\u00e9'");
  CHECK_EQ(errors[0].loc.length, 2);
}
