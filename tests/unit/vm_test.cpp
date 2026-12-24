#include "vm.h"

#include <filesystem>
#include <fstream>
#include <sstream>

#include "session.h"
#include "test.h"

using namespace loonie;

namespace {

struct Repl {
  // Runs one entry and returns what it printed, or the error message.
  std::string enter(const std::string& code) {
    out.str("");
    try {
      session.run(session.add("repl", code, directory));
    } catch (const std::runtime_error& error) {
      return out.str() + "error: " + error.what();
    }
    return out.str();
  }

  std::string directory = "";  // where imported files are
  std::ostringstream out;
  Session session{{.repl = true}, out};
};

}  // namespace

TEST(vm_keeps_state_between_repl_entries) {
  Repl repl;
  CHECK_EQ(repl.enter("let x = 2"), "");
  CHECK_EQ(repl.enter("fn double() -> int { return x * 2; }"), "");
  CHECK_EQ(repl.enter("x = 21;"), "");
  CHECK_EQ(repl.enter("double()"), "42\n");
  CHECK_EQ(repl.enter("let x = \"new\""), "");
  CHECK_EQ(repl.enter("x"), "new\n");
  CHECK_EQ(repl.enter("double()"), "42\n");  // still uses the old x
}

TEST(vm_recovers_from_errors_in_the_repl) {
  Repl repl;
  CHECK_EQ(repl.enter("let a = 1; let b = c;"), "error: undefined name 'c'");
  CHECK_EQ(repl.enter("a"), "error: undefined name 'a'");  // the whole entry was dropped
  CHECK_EQ(repl.enter("let d = [1][5];"),
           "error: index 5 is out of range for an array of length 1");
  CHECK_EQ(repl.enter("d"), "error: 'd' is used before its let statement has run");
  CHECK_EQ(repl.enter("let d = 3; d"), "3\n");
}

TEST(vm_keeps_generics_between_repl_entries) {
  Repl repl;
  CHECK_EQ(repl.enter("struct Tag { a: int } struct Box<T> { value: T, tag: Tag }"), "");
  CHECK_EQ(repl.enter("fn one() -> int { return 1; } fn f<T>(x: T) -> int { return one(); }"), "");
  CHECK_EQ(repl.enter("f(true)"), "1\n");
  // Copies made later still mean what the declarations meant.
  CHECK_EQ(repl.enter("struct Tag { b: string } fn one() -> int { return 2; }"), "");
  CHECK_EQ(repl.enter("f(true) + f('c')"), "2\n");
  CHECK_EQ(repl.enter("Box(1, Tag(\"new\"))"),
           "error: argument 2 of 'Box' must be Tag, but this is Tag");
  // An entry that fails takes its copies with it, and the next one makes them again.
  CHECK_EQ(repl.enter("f(1.5); oops"), "error: undefined name 'oops'");
  CHECK_EQ(repl.enter("f(1.5)"), "1\n");
  CHECK_EQ(repl.enter("fn f<T>(x: [T]) -> T { return x[0]; } f([7])"), "7\n");
}

TEST(vm_keeps_enums_between_repl_entries) {
  Repl repl;
  CHECK_EQ(repl.enter("enum Color { Red, Green } let c = Red;"), "");
  CHECK_EQ(repl.enter("print(match c { Red => 1, Green => 2 })"), "1\n");
  CHECK_EQ(repl.enter("let last: Color? = Some(c); last"), "Some(Red)\n");
  // A newer enum takes over the names, and the values of the old one stay what they are.
  CHECK_EQ(repl.enter("enum Color { Red(int), Blue }"), "");
  CHECK_EQ(repl.enter("Red(5)"), "Red(5)\n");
  CHECK_EQ(repl.enter("Green"), "error: undefined name 'Green'");
  CHECK_EQ(repl.enter("c"), "Red\n");
  CHECK_EQ(repl.enter("print(match c { Red => 1, Green => 2 })"), "1\n");
}

TEST(vm_keeps_methods_between_repl_entries) {
  Repl repl;
  CHECK_EQ(repl.enter("struct P { x: int } let p = P(2);"), "");
  CHECK_EQ(repl.enter("impl P { fn twice(self) -> int { return self.x * 2; } }"), "");
  CHECK_EQ(repl.enter("p.twice()"), "4\n");
  // The newest one counts, but functions that are compiled already keep what they had.
  CHECK_EQ(repl.enter("fn old() -> int { return p.twice(); }"), "");
  CHECK_EQ(repl.enter("impl P { fn twice(self) -> int { return self.x + self.x + 1; } }"), "");
  CHECK_EQ(repl.enter("print(p.twice(), old())"), "5 4\n");
  CHECK_EQ(repl.enter("interface Twice { fn twice(self) -> int; }"), "");
  CHECK_EQ(repl.enter("fn four<T: Twice>(x: T) -> int { return x.twice() * 2; } four(p)"), "10\n");
  CHECK_EQ(repl.enter("four(1)"), "error: int does not fit Twice, which 'four' needs");
}

TEST(vm_sees_private_names_of_earlier_repl_lines) {
  Repl repl;
  CHECK_EQ(repl.enter("struct Counter { _count: int }"), "");
  CHECK_EQ(repl.enter("Counter(4)._count"), "4\n");
  CHECK_EQ(repl.enter("Set<int>()"),
           "error: 'Set' has private fields, so only its own file can write Set(...)");
}

TEST(vm_imports_at_any_time_in_the_repl) {
  Repl repl;
  CHECK_EQ(repl.enter("let x = 1;"), "");
  CHECK_EQ(repl.enter("import std.math { gcd };"), "");
  CHECK_EQ(repl.enter("math.gcd(12, 18)"), "error: undefined name 'math'");
  CHECK_EQ(repl.enter("import std.math;"), "");
  CHECK_EQ(repl.enter("math.gcd(12, 18)"), "6\n");
  CHECK_EQ(repl.enter("gcd(4, y)"), "error: undefined name 'y'");
  CHECK_EQ(repl.enter("gcd(4, x)"), "1\n");
  CHECK_EQ(repl.enter("import std.moth;"), "error: the standard library has no 'std.moth'");
  CHECK_EQ(repl.enter("print(math.floor(2.5))"), "2.0\n");
}

TEST(vm_imports_a_corrected_file_in_the_repl) {
  std::filesystem::path folder = std::filesystem::temp_directory_path() / "loonie-repl-test";
  std::filesystem::create_directories(folder);
  auto write = [&](const char* name, const char* text) {
    std::ofstream(folder / name) << text;
  };
  Repl repl{.directory = folder.string() + "/"};
  write("good.loonie", "impl int { fn twice(self) -> int { return self * 2; } }");
  write("bad.loonie", "fn four() -> int { return 2.twice( }");
  std::string wrong = "error: expected an expression, found '}'";
  CHECK_EQ(repl.enter("import good; import bad;"), wrong);
  CHECK_EQ(repl.enter("1.twice()"), "error: int has no method 'twice'");
  CHECK_EQ(repl.enter("import good; import bad;"), wrong);
  write("bad.loonie", "fn four() -> int { return 2.twice() + 0.0; }");
  CHECK_EQ(repl.enter("import good; import bad;"),
           "error: operator '+' cannot combine int and float");
  write("bad.loonie", "fn four() -> int { return 2.twice(); }");
  CHECK_EQ(repl.enter("import good; import bad;"), "");
  CHECK_EQ(repl.enter("print(1.twice(), bad.four())"), "2 4\n");
}

TEST(vm_reports_the_whole_call_chain) {
  std::ostringstream out;
  Session session({}, out);
  try {
    session.run(session.add("test", "fn a() { b(1); }\nfn b(x: int) { print(x / 0); }\na();"));
    CHECK(false);
  } catch (const RuntimeError& error) {
    CHECK_EQ(error.trace.size(), 3u);
    CHECK_EQ(error.trace[0].function, "b");
    CHECK_EQ(error.trace[1].function, "a");
    CHECK_EQ(error.trace[2].function, "script");
    CHECK_EQ(error.trace[0].loc.line, 2);
    CHECK_EQ(error.trace[2].loc.line, 3);
  }
}

TEST(vm_stops_at_the_heap_limit) {
  std::ostringstream out;
  Session session({.heap = {.maxBytes = 1 << 20}}, out);
  std::string message;
  try {
    session.run(session.add("test", "let s = \"ab\"; while true { s = s + s; print(len(s)); }"));
  } catch (const RuntimeError& error) {
    message = error.what();
  }
  CHECK_EQ(message, "out of memory (the limit is 1 MB)");
  CHECK(out.str().ends_with("\n524288\n"));
}

TEST(vm_collects_while_running) {
  std::ostringstream out;
  Session session({}, out);
  session.run(session.add("test", "let s = \"\"; for i in 0..100000 { s = str(i); } print(s);"));
  CHECK_EQ(out.str(), "99999\n");
  CHECK(session.heapStats().collections > 0);
  CHECK(session.heapStats().peakBytes < 4 << 20);
}
