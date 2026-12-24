#include "diagnostics.h"

#include "test.h"

using namespace loonie;

namespace {

const Sources kSources = [] {
  Sources all;
  all.add("test", "let a = 1;\nlet b = 2;\nlet c = 3;\n\tlet a = \"\u00e9\" + 4;\n");
  all.add("other", "fn f() {}\n");
  return all;
}();

}  // namespace

TEST(diagnostics_show_labels_in_the_order_of_the_source) {
  Diagnostic d{Code::AlreadyDeclared, {4, 6, 1}, "twice", "rename it", {{{1, 5, 1}, "first"}}};
  CHECK_EQ(format(d, kSources),
           "error[E202]: twice\n"
           " --> test:4:6\n"
           "  |\n"
           "1 | let a = 1;\n"
           "  |     - first\n"
           "...\n"
           "4 | \tlet a = \"\u00e9\" + 4;\n"
           "  | \t    ^\n"
           "  = help: rename it\n");
}

TEST(diagnostics_show_labels_from_other_files_last) {
  Diagnostic d{Code::AlreadyDeclared, {2, 5, 1, 0}, "twice", "", {{{1, 4, 1, 1}, "here"}}};
  CHECK_EQ(format(d, kSources),
           "error[E202]: twice\n"
           " --> test:2:5\n"
           "  |\n"
           "2 | let b = 2;\n"
           "  |     ^\n"
           " ::: other:1:4\n"
           "  |\n"
           "1 | fn f() {}\n"
           "  |    - here\n");
}

TEST(diagnostics_count_characters_and_not_bytes) {
  Diagnostic d{Code::OperatorType, {4, 10, 4}, "wrong"};
  std::string text = format(d, kSources);
  CHECK(text.ends_with("  | \t        ^~~\n"));
}

TEST(diagnostics_are_sorted_and_limited) {
  Diagnostics all;
  for (int line = 30; line > 0; --line) all.add({Code::UndefinedName, {line, 1, 1}, "x"});
  try {
    all.throwIfAny();
  } catch (const CompileError& error) {
    CHECK_EQ(error.diagnostics.size(), 30u);
    CHECK_EQ(error.diagnostics[0].loc.line, 1);
    CHECK(format(error, kSources).ends_with("\nand 10 more errors\n"));
  }
  CHECK(all.empty());
}
