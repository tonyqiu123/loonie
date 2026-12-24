#include "check/checker.h"
#include "syntax/parser.h"
#include "test.h"

using namespace loonie;

namespace {

struct Checked {
  explicit Checked(const std::string& code) : source{"test", code}, checker(types, false) {
    syntax::Block parsed = parse(tokenize(source, diagnostics), diagnostics);
    program = checker.check(std::move(parsed), {}, diagnostics);
  }

  const LetStmt& let(size_t i) const { return std::get<LetStmt>(program.at(i)->node); }
  std::string typeOf(size_t i) const { return let(i).symbol->type->name; }

  Source source;
  Diagnostics diagnostics;
  TypeTable types;
  Checker checker;
  Block program;
};

std::string errorOf(const std::string& code) {
  std::string all;
  for (const Diagnostic& d : Checked(code).diagnostics.take()) {
    all += (all.empty() ? "" : " | ") + d.message;
  }
  return all.empty() ? "no error" : all;
}

}  // namespace

TEST(checker_infers_let_types) {
  Checked c("let a = 1 + 2; let b = [1.5, 2.0]; let c = b[0] < 3.0; let d = \"x\"[0];"
            "let e = fn(x: int) -> [bool] { return [c]; }; let f = e(a); let g = [[a]; 3];");
  CHECK_EQ(c.typeOf(0), "int");
  CHECK_EQ(c.typeOf(1), "[float]");
  CHECK_EQ(c.typeOf(2), "bool");
  CHECK_EQ(c.typeOf(3), "char");
  CHECK_EQ(c.typeOf(4), "fn(int) -> [bool]");
  CHECK_EQ(c.typeOf(5), "[bool]");
  CHECK_EQ(c.typeOf(6), "[[int]]");
}

TEST(checker_makes_equal_types_one_pointer) {
  Checked c("let a = [1]; let b = [2, 3]; let f = fn(x: int) { }; let g = fn(y: int) { };");
  CHECK(c.let(0).symbol->type == c.let(1).symbol->type);
  CHECK(c.let(2).symbol->type == c.let(3).symbol->type);
}

TEST(checker_makes_one_copy_for_each_set_of_type_arguments) {
  Checked c("fn id<T>(x: T) -> T { return x; } fn unused<T>(x: T) { id([x]); }"
            "id(1); id(2); id(id(true)); id<string>; fn f() { id([1]); }");
  std::vector<std::string> names;
  for (const auto& stmt : c.program) {
    if (const auto* fn = std::get_if<FnStmt>(&stmt->node)) names.push_back(fn->function->name);
  }
  CHECK(names == std::vector<std::string>({"id<int>", "id<bool>", "id<string>", "id<[int]>", "f"}));
}

TEST(checker_gives_equal_copies_one_type) {
  Checked c("struct Box<T> { value: T } let a = Box(1); let b: Box<int> = Box(2); let c = Box(a);"
            "let d = a.value; let e = c.value;");
  CHECK_EQ(c.typeOf(0), "Box<int>");
  CHECK(c.let(0).symbol->type == c.let(1).symbol->type);
  CHECK_EQ(c.typeOf(2), "Box<Box<int>>");
  CHECK_EQ(c.typeOf(3), "int");
  CHECK_EQ(c.typeOf(4), "Box<int>");
}

TEST(checker_decides_how_enums_are_stored) {
  auto form = [](const std::string& code) { return Checked(code).let(0).symbol->type->form; };
  CHECK(form("enum A { X, Y, Z } let a = X;") == EnumForm::Index);
  CHECK(form("enum A { X(string), Y } let a = Y;") == EnumForm::Nullable);
  CHECK(form("enum A { X, Y([int]) } let a = X;") == EnumForm::Nullable);
  CHECK(form("enum A { X(int), Y } let a = Y;") == EnumForm::Object);
  CHECK(form("enum A { X(string), Y, Z } let a = Y;") == EnumForm::Object);
  CHECK(form("enum A { X(string, string), Y } let a = Y;") == EnumForm::Object);
  // Null can only mean one thing. In A it is Y, so B needs objects to tell Y from its own Q.
  Checked c("enum A { X(B), Y } enum B { P(A), Q } let a = Y; let b = Q;");
  CHECK((c.let(0).symbol->type->form == EnumForm::Nullable) !=
        (c.let(1).symbol->type->form == EnumForm::Nullable));
}

TEST(checker_lowers_match) {
  auto tree = [](const std::string& code) {
    Checked c("enum E { A(int), B(int), C } " + code);
    CHECK(c.diagnostics.empty());
    return dumpTree(c.program);
  };
  // Variants with the same arm share a case, and the payload goes right into the variable.
  CHECK_EQ(tree("match A(1) { A(x) => print(x), B(_) | C => {} }"),
           "Block\n"
           "  Match\n"
           "    Variant A : E\n"
           "      Int 1 : int\n"
           "    A(x)\n"
           "      Call print : void\n"
           "        Name x : int\n"
           "    B | C\n");
  // An arm that two places of the tree lead to is there once, behind the tree.
  std::string shared = tree("let e = C; match e { A(1) => {}, B(1) => {}, _ => print(7) }");
  CHECK_EQ(shared.find("Int 7"), shared.rfind("Int 7"));
  CHECK(shared.find("chosen") != std::string::npos);
}

TEST(checker_looks_at_each_value_once) {
  Checked c("enum E { A, B, C } struct P { a: E, b: E } let p = P(A, B);"
            "match p { P(A, A) => {}, P(B, B) => {}, P(A, B) => {}, P(B, A) => {}, _ => {} }");
  std::string tree = dumpTree(c.program);
  size_t matches = 0;
  for (size_t at = tree.find("Match"); at != std::string::npos; at = tree.find("Match", at + 1)) {
    ++matches;
  }
  CHECK_EQ(matches, 3u);  // one for a, and one for b in each of A and B
}

TEST(checker_turns_methods_into_functions) {
  auto tree = [](const std::string& code) {
    Checked c(code);
    CHECK(c.diagnostics.empty());
    return dumpTree(c.program);
  };
  // Only what is called gets compiled, under a name that says which type it is for.
  CHECK_EQ(tree("impl<T> [T] { fn first(self) -> T { return self[0]; } fn unused(self) {} }"
                "print([5].first());"),
           "Fn [int].first(self)\n"
           "  Return\n"
           "    Index : int\n"
           "      Name self : [int]\n"
           "      Int 0 : int\n"
           "Call print : void\n"
           "  Call [int].first : int\n"
           "    Array : [int]\n"
           "      Int 5 : int\n");
  std::string less = tree("struct V { n: int } impl V {"
                          "fn compare(self, other: V) -> int { return self.n - other.n; } }"
                          "print(V(1) < V(2));");
  CHECK(less.find("  Binary < : bool\n"
                  "    Call V.compare : int\n") != std::string::npos);
}

TEST(checker_rewrites_shorthand) {
  auto tree = [](const std::string& code) { return dumpTree(Checked(code).program); };
  CHECK_EQ(tree("const N = 2 * 3; print(N);"), "Call print : void\n  Int 6 : int\n");
  CHECK_EQ(tree("print(f\"{1}a\", ~5, int('a'));"),
           "Call print : void\n"
           "  Binary + : string\n"
           "    Call str : string\n"
           "      Int 1 : int\n"
           "    String \"a\" : string\n"
           "  Binary ^ : int\n"
           "    Int 5 : int\n"
           "    Int -1 : int\n"
           "  Int 97 : int\n");
  CHECK_EQ(tree("for c in \"ab\" { print(c); }"),
           "Block\n"
           "  Let items\n"
           "    String \"ab\" : string\n"
           "  For position\n"
           "    Int 0 : int\n"
           "    Call len : int\n"
           "      Name items : string\n"
           "    Do\n"
           "      Let c\n"
           "        Index : char\n"
           "          Name items : string\n"
           "          Name position : int\n"
           "      Block\n"
           "        Call print : void\n"
           "          Name c : char\n");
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

TEST(checker_reports_an_undefined_name_once) {
  CHECK_EQ(errorOf("let a = x + 1; let b = x * a; a.b[b](x);"), "undefined name 'x'");
  CHECK_EQ(errorOf("x = 1; let x = 2; x += true;"),
           "undefined name 'x' | operator '+' cannot combine int and bool");
}

TEST(checker_goes_on_after_an_error) {
  CHECK_EQ(errorOf("fn f(a: Foo) -> int { return a.b; } let c: bool = f(1); f();"),
           "unknown type 'Foo' | the value of 'c' must be bool, but this is int | "
           "'f' takes 1 argument, but got 0");
}

TEST(checker_links_symbols_to_their_declaration) {
  Checked c("let a = 1;\nlet b = fn(p: int) -> int { return p + a; };");
  CHECK_EQ(c.let(0).symbol->loc.line, 1);
  CHECK_EQ(c.let(0).symbol->loc.column, 5);
  const Function& f = *std::get<Lambda>(c.let(1).init->node).function;
  const auto& sum = std::get<Binary>(std::get<ReturnStmt>(f.body.at(0)->node).value->node);
  CHECK(std::get<Name>(sum.left->node).symbol == f.params.at(0));
  CHECK_EQ(f.params.at(0)->loc.column, 12);
}

TEST(checker_repeats_a_variable_in_a_compound_assignment) {
  Checked c("let a = 1; a += 2; let b = [1]; b[0] += 2;");
  CHECK(!std::get<AssignStmt>(c.program.at(1)->node).compound);
  CHECK(std::get<AssignStmt>(c.program.at(3)->node).compound.has_value());
}
