#include "optimizer.h"

#include <sstream>

#include "session.h"
#include "test.h"

using namespace loonie;

namespace {

// The optimized tree of a program, as text.
std::string optimized(const std::string& code, bool repl = false) {
  std::ostringstream out;
  Session session({.repl = repl}, out);
  return dumpTree(session.analyze({"test", code}));
}

std::string foldedValue(const std::string& expression) {
  std::string tree = optimized("print(" + expression + ");");
  size_t start = tree.find("\n  ") + 3;
  return tree.substr(start, tree.find('\n', start) - start);
}

}  // namespace

TEST(optimizer_folds_literals) {
  CHECK_EQ(foldedValue("1 + 2 * 3"), "Int 7 : int");
  CHECK_EQ(foldedValue("-(2.5 * 2.0)"), "Float -5.0 : float");
  CHECK_EQ(foldedValue("\"a\" + \"b\" + \"c\""), "String \"abc\" : string");
  CHECK_EQ(foldedValue("9223372036854775807 + 1"), "Int -9223372036854775808 : int");
  CHECK_EQ(foldedValue("!(1 < 2) || 3 != 3"), "Bool false : bool");
}

TEST(optimizer_leaves_errors_to_the_vm) {
  CHECK_EQ(foldedValue("1 / 0"), "Binary / : int");
  CHECK_EQ(foldedValue("1 % (2 - 2)"), "Binary % : int");
}

TEST(optimizer_short_circuits) {
  CHECK_EQ(optimized("fn f() -> bool { return false && f(); }"),
           "Fn f()\n  Return\n    Bool false : bool\n");
  CHECK_EQ(optimized("fn f() -> bool { return true && f(); }"),
           "Fn f()\n  Return\n    Call f : bool\n");
  CHECK_EQ(optimized("fn f() -> bool { return f() && true; }"),
           "Fn f()\n  Return\n    Binary && : bool\n      Call f : bool\n      Bool true : bool\n");
}

TEST(optimizer_replaces_constant_variables) {
  CHECK_EQ(optimized("fn f() -> int { let a = 2; let b = a * 3; return b + 1; }"),
           "Fn f()\n  Return\n    Int 7 : int\n");
  // b is assigned again, so it has to stay a variable.
  CHECK_EQ(optimized("fn f() -> int { let b = 1; b = 2; return b; }"),
           "Fn f()\n  Let b\n    Int 1 : int\n  Assign\n    Name b : int\n    Int 2 : int\n"
           "  Return\n    Name b : int\n");
}

TEST(optimizer_keeps_globals_that_may_be_read_too_early) {
  std::string safe = optimized("let a = 1; fn f() -> int { return a; }");
  CHECK_EQ(safe, "Fn f()\n  Return\n    Int 1 : int\n");
  std::string early = optimized("f(); let a = 1; fn f() -> int { return a; }");
  CHECK(early.find("Name a") != std::string::npos);
}

TEST(optimizer_leaves_repl_variables_alone) {
  CHECK_EQ(optimized("let a = 1;", true), "Let a\n  Int 1 : int\n");
}

TEST(optimizer_removes_dead_code) {
  CHECK_EQ(optimized("fn f() -> int { return 1; print(2); }"),
           "Fn f()\n  Return\n    Int 1 : int\n");
  CHECK_EQ(optimized("while false { print(1); } if false { print(2); }"), "");
  CHECK_EQ(optimized("if 1 < 2 { print(1); } else { print(2); }"),
           "Block\n  Call print : void\n    Int 1 : int\n");
  CHECK_EQ(optimized("while true { }"), "While\n  Bool true : bool\n  Do\n");
}
