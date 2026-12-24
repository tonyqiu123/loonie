#include "lexer.h"
#include "test.h"

using namespace loonie;

namespace {

// All token texts, separated by spaces.
std::string texts(const std::string& code) {
  std::string out;
  Source source{"test", code};
  for (const Token& token : tokenize(source)) {
    if (token.kind != Tok::End) out += (out.empty() ? "" : " ") + std::string(token.text);
  }
  return out;
}

std::string errorOf(const std::string& code) {
  try {
    Source source{"test", code};
    tokenize(source);
  } catch (const CompileError& error) {
    return error.what();
  }
  return "no error";
}

}  // namespace

TEST(lexer_splits_symbols_greedily) {
  CHECK_EQ(texts("a<=b<c==d=e->f-g..h.i&&!j!=k"),
           "a <= b < c == d = e -> f - g .. h . i && ! j != k");
}

TEST(lexer_tells_keywords_from_names) {
  Source source{"test", "let letter iff if"};
  auto tokens = tokenize(source);
  CHECK(tokens[0].kind == Tok::Let);
  CHECK(tokens[1].kind == Tok::Identifier);
  CHECK(tokens[2].kind == Tok::Identifier);
  CHECK(tokens[3].kind == Tok::If);
}

TEST(lexer_tells_floats_from_ranges) {
  Source source{"test", "1.5 0..9 2e3 4e"};
  auto tokens = tokenize(source);
  CHECK(tokens[0].kind == Tok::Float);
  CHECK(tokens[1].kind == Tok::Int);
  CHECK(tokens[2].kind == Tok::DotDot);
  CHECK(tokens[3].kind == Tok::Int);
  CHECK(tokens[4].kind == Tok::Float);
  CHECK(tokens[5].kind == Tok::Int);  // "4e" is 4 followed by the name e
  CHECK(tokens[6].kind == Tok::Identifier);
}

TEST(lexer_tracks_positions) {
  Source source{"test", "a // note\n  bcd\n"};
  auto tokens = tokenize(source);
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
  CHECK_EQ(errorOf("a & b"), "unexpected character '&'");
}
