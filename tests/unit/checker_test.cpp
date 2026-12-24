#include "checker.h"
#include "parser.h"
#include "test.h"

using namespace loonie;

namespace {

struct Checked {
  explicit Checked(const std::string& code)
      : source{"test", code}, checker(types, false), program(parse(tokenize(source))) {
    checker.check(program);
  }

  const LetStmt& let(size_t i) const { return std::get<LetStmt>(program.at(i)->node); }
  std::string typeOf(size_t i) const { return let(i).symbol->type->name; }

  Source source;
  TypeTable types;
  Checker checker;
  Block program;
};

std::string errorOf(const std::string& code) {
  try {
    Checked checked(code);
  } catch (const CompileError& error) {
    return error.what();
  }
  return "no error";
}

}  // namespace

TEST(checker_infers_let_types) {
  Checked c("let a = 1 + 2; let b = [1.5, 2.0]; let c = b[0] < 3.0; let d = \"x\"[0];"
            "let e = fn(x: int) -> [bool] { return [c]; }; let f = e(a); let g = [[a]; 3];");
  CHECK_EQ(c.typeOf(0), "int");
  CHECK_EQ(c.typeOf(1), "[float]");
  CHECK_EQ(c.typeOf(2), "bool");
  CHECK_EQ(c.typeOf(3), "string");
  CHECK_EQ(c.typeOf(4), "fn(int) -> [bool]");
  CHECK_EQ(c.typeOf(5), "[bool]");
  CHECK_EQ(c.typeOf(6), "[[int]]");
}

TEST(checker_makes_equal_types_one_pointer) {
  Checked c("let a = [1]; let b = [2, 3]; let f = fn(x: int) { }; let g = fn(y: int) { };");
  CHECK(c.let(0).symbol->type == c.let(1).symbol->type);
  CHECK(c.let(2).symbol->type == c.let(3).symbol->type);
}

TEST(checker_passes_types_down_to_nil_and_empty_arrays) {
  CHECK_EQ(errorOf("struct N { next: N } let a = [N(nil), nil]; let b: [[int]] = [[], [1]];"),
           "no error");
  CHECK_EQ(errorOf("struct N { next: N } fn f() -> N { return nil; } f() == nil; nil != f();"),
           "no error");
  CHECK_EQ(errorOf("nil == nil;"), "cannot tell which struct this nil stands for");
}

TEST(checker_compares_structs_by_declaration) {
  CHECK_EQ(errorOf("struct A { x: int } struct B { x: int } let a: A = B(1);"),
           "the value of 'a' must be A, but this is B");
}

TEST(checker_marks_captured_and_assigned_variables) {
  Checked c("let a = 1; let b = 2; let c = 3; let d = 4;"
            "fn f() -> int { b = 5; return a + b; } c = 6; d;");
  auto flags = [&](size_t i) {
    const Symbol& s = *c.let(i).symbol;
    return std::string(s.captured ? "captured " : "") + (s.assigned ? "assigned" : "");
  };
  CHECK_EQ(flags(0), "captured ");
  CHECK_EQ(flags(1), "captured assigned");
  CHECK_EQ(flags(2), "assigned");
  CHECK_EQ(flags(3), "");
}

TEST(checker_finds_missing_returns) {
  CHECK_EQ(errorOf("fn f(x: bool) -> int { if x { return 1; } else { return 2; } }"), "no error");
  CHECK_EQ(errorOf("fn f(x: bool) -> int { { return 1; } }"), "no error");
  CHECK_EQ(errorOf("fn f(x: bool) -> int { while x { return 1; } }"),
           "'f' can reach its end without returning int");
}

TEST(checker_hides_builtins_behind_user_names) {
  CHECK_EQ(errorOf("fn len(x: int) -> int { return x; } let a: int = len(5);"), "no error");
}
