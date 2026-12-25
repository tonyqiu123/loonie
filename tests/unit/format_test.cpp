#include "format.h"

#include <algorithm>

#include "diagnostics.h"
#include "test.h"

using namespace loonie;

namespace {

std::string formatted(std::string text) {
  std::string once = format(Source{"test", std::move(text)});
  // Formatting again must not change anything, whatever the test is about.
  CHECK_EQ(format(Source{"test", once}), once);
  return once;
}

}  // namespace

TEST(format_spacing) {
  CHECK_EQ(formatted("let   x=1+2 *-3 ;let y:[ int ]=[ 1 , 2 ];"),
           "let x = 1 + 2 * -3;\nlet y: [int] = [1, 2];\n");
  CHECK_EQ(formatted("let ok=! a&&b [ 0 ]( 1 ).c<-2;for i in 0 .. n{f( );}"),
           "let ok = !a && b[0](1).c < -2;\nfor i in 0..n { f(); }\n");
  CHECK_EQ(formatted("fn f( g:fn( int )->int,n:int )->fn( )->int{return g;}"),
           "fn f(g: fn(int) -> int, n: int) -> fn() -> int { return g; }\n");
}

TEST(format_blocks) {
  // A short block stays on its line if it was written that way.
  CHECK_EQ(formatted("if a { x = 1; }"), "if a { x = 1; }\n");
  CHECK_EQ(formatted("if a {\nx = 1; }"), "if a {\n  x = 1;\n}\n");
  CHECK_EQ(formatted("if a { x = 1; y = 2; }"), "if a {\n  x = 1;\n  y = 2;\n}\n");
  // All branches of an if look alike.
  CHECK_EQ(formatted("if a { x = 1; } else if b {\nx = 2; } else { }"),
           "if a {\n  x = 1;\n} else if b {\n  x = 2;\n} else {}\n");
  CHECK_EQ(formatted("fn f() { while a { b(); } }"), "fn f() {\n  while a { b(); }\n}\n");
}

TEST(format_blank_lines) {
  CHECK_EQ(formatted("\n\n\na();\n\n\n\nb();\nc();\n\n\n"), "a();\n\nb();\nc();\n");
  CHECK_EQ(formatted("fn f() {\n\n  a();\n\n  b();\n\n}"), "fn f() {\n  a();\n\n  b();\n}\n");
  CHECK_EQ(formatted(""), "");
}

TEST(format_comments) {
  CHECK_EQ(formatted("//one\n\n// two\na(); // three\nb();\n  // four"),
           "//one\n\n// two\na();  // three\nb();\n// four\n");
  CHECK_EQ(formatted("fn f() { // why\n  a();\n    // last\n}"),
           "fn f() {  // why\n  a();\n  // last\n}\n");
  CHECK_EQ(formatted("fn f() {\n// nothing yet\n}"), "fn f() {\n  // nothing yet\n}\n");
  // Comments in the middle of a statement stay next to the same tokens.
  CHECK_EQ(formatted("f(a, // first\nb // second\n);"),
           "f(\n  a,  // first\n  b,  // second\n);\n");
  CHECK_EQ(formatted("let x = 1 + // one\n2;"), "let x = 1\n  +  // one\n  2;\n");
  CHECK_EQ(formatted("if a { b(); }\n// otherwise\nelse { c(); }"),
           "if a {\n  b();\n}\n// otherwise\nelse {\n  c();\n}\n");
}

TEST(format_aligned_comments) {
  CHECK_EQ(formatted("a(); // one\nlonger(); // two\nb();\nc(); // three"),
           "a();       // one\nlonger();  // two\nb();\nc();  // three\n");
  // Neither an empty line nor another indent is part of a block.
  CHECK_EQ(formatted("while a { // one\nlonger(); // two\n\nb(); // three\n}"),
           "while a {  // one\n  longer();  // two\n\n  b();  // three\n}\n");
  // The longest comment has to fit behind the longest line.
  std::string name(60, 'x');
  CHECK_EQ(formatted("a(); // " + name + "\n" + name + "(); // two"),
           "a();  // " + name + "\n" + name + "();  // two\n");
}

TEST(format_long_lines) {
  std::string name(30, 'x');
  CHECK_EQ(formatted("call(" + name + "1, " + name + "2, " + name + "3, " + name + "4);"),
           "call(\n  " + name + "1,\n  " + name + "2,\n  " + name + "3,\n  " + name + "4,\n);\n");
  // The loosest operators break first.
  CHECK_EQ(formatted("let ok = " + name + " * 2 < 3 && " + name + " < 4 && " + name + " > 5;"),
           "let ok = " + name + " * 2 < 3\n  && " + name + " < 4\n  && " + name + " > 5;\n");
  CHECK_EQ(formatted("if " + name + " && " + name + " && " + name + " && b { return; }"),
           "if " + name + "\n      && " + name + "\n      && " + name + "\n      && b {\n"
           "  return;\n}\n");
}

TEST(format_lists) {
  CHECK_EQ(formatted("struct P { x: int, y: int, }"), "struct P { x: int, y: int }\n");
  CHECK_EQ(formatted("struct P {\nx: int, y: int }"), "struct P {\n  x: int,\n  y: int,\n}\n");
  CHECK_EQ(formatted("let m = [\n[1, 2],\n[3, 4]];"), "let m = [\n  [1, 2],\n  [3, 4],\n];\n");
  CHECK_EQ(formatted("let a = [0; n + 1];"), "let a = [0; n + 1];\n");
  // Many numbers share lines.
  std::string numbers = "1000";
  for (int i = 1001; i < 1040; ++i) numbers += ", " + std::to_string(i);
  std::string result = formatted("let a = [" + numbers + "];");
  CHECK(result.starts_with("let a = [\n  1000, 1001, "));
  CHECK_EQ(std::count(result.begin(), result.end(), '\n'), 5);
}

TEST(format_lambdas) {
  // A function value at the end of a call does not spread the call out.
  CHECK_EQ(formatted("each(items, fn(x: int) {\nprint(x); print(x);\n});"),
           "each(items, fn(x: int) {\n  print(x);\n  print(x);\n});\n");
  CHECK_EQ(formatted("let f = fn(x: int) -> int { return x; };"),
           "let f = fn(x: int) -> int { return x; };\n");
}

TEST(format_function_values_before_the_last_argument) {
  CHECK_EQ(formatted("f(fn() {\na(); b(); }, fn() { c(); });"),
           "f(\n  fn() {\n    a();\n    b();\n  },\n  fn() { c(); },\n);\n");
}

TEST(format_long_parameter_lists) {
  std::string name(40, 'x');
  CHECK_EQ(formatted("fn f(" + name + ": int, " + name + "2: int) -> int { return 1; }"),
           "fn f(\n  " + name + ": int,\n  " + name + "2: int,\n) -> int {\n  return 1;\n}\n");
}

TEST(format_type_lists) {
  CHECK_EQ(formatted("struct Pair < A,B >{ a : A , b : B }"), "struct Pair<A, B> { a: A, b: B }\n");
  CHECK_EQ(formatted("fn f < T > ( x : Map < string , List < T >> ) ->T{ return g<T> ( x ) ; }"),
           "fn f<T>(x: Map<string, List<T>>) -> T { return g<T>(x); }\n");
  CHECK_EQ(formatted("let ok=a<b&&c>d;let s=Stack<int> ( );"),
           "let ok = a < b && c > d;\nlet s = Stack<int>();\n");
}

TEST(format_short_lambdas) {
  CHECK_EQ(formatted("let twice=fn( x )=>x*2;map(xs,fn(x)=>x<3);"),
           "let twice = fn(x) => x * 2;\nmap(xs, fn(x) => x < 3);\n");
}

TEST(format_enums_and_match) {
  CHECK_EQ(formatted("enum Option < T >{Some( T ),None}"), "enum Option<T> { Some(T), None }\n");
  CHECK_EQ(formatted("let s=match x{ A|B=>1,P(a,_) if a<2=>a , };"),
           "let s = match x { A | B => 1, P(a, _) if a < 2 => a };\n");
  // An arm with a block needs no comma, and gets none.
  CHECK_EQ(formatted("match x {\nA=>{ f(); g(); }\nB=>{ h(); },\n_=>{} }"),
           "match x {\n  A => {\n    f();\n    g();\n  }\n  B => { h(); },\n  _ => {}\n}\n");
  CHECK_EQ(formatted("if let Some( x )=f( ){g( x );}while let P(x)=s{h();}"),
           "if let Some(x) = f() { g(x); }\nwhile let P(x) = s { h(); }\n");
  CHECK_EQ(formatted("let Some(x)=y else{return;};let z: int ?=f() ?+g() ?.h;"),
           "let Some(x) = y else { return; };\nlet z: int? = f()? + g()?.h;\n");
}

TEST(format_methods) {
  CHECK_EQ(formatted("impl <T> [ T ]{fn len(self)->int{return 1;}}"),
           "impl<T> [T] {\n  fn len(self) -> int { return 1; }\n}\n");
  CHECK_EQ(formatted("interface Ordered { fn compare(self,other:Self)->int; }"),
           "interface Ordered { fn compare(self, other: Self) -> int; }\n");
  CHECK_EQ(formatted("interface A { fn f(self); fn g(self); }"),
           "interface A {\n  fn f(self);\n  fn g(self);\n}\n");
  CHECK_EQ(formatted("fn max<T:Ordered+Equal>(a:T)->T{return a;}"),
           "fn max<T: Ordered + Equal>(a: T) -> T { return a; }\n");
}

TEST(format_imports) {
  CHECK_EQ(formatted("import a . b;import a.b as c{ x,Y , };let p:c . Y=c.f( 1 );"),
           "import a.b;\nimport a.b as c { x, Y };\nlet p: c.Y = c.f(1);\n");
  std::string name(40, 'x');
  CHECK_EQ(formatted("import a { " + name + ", " + name + "y, " + name + "z };"),
           "import a {\n  " + name + ",\n  " + name + "y,\n  " + name + "z,\n};\n");
  CHECK_EQ(formatted("extern  fn sin( x:float )->float;"), "extern fn sin(x: float) -> float;\n");
}

TEST(format_newer_syntax) {
  CHECK_EQ(formatted("const N=0xff;for i , x in items[ 1 .. ]{x+=~i<<2;}"),
           "const N = 0xff;\nfor i, x in items[1..] { x += ~i << 2; }\n");
  CHECK_EQ(formatted("let s=f\"{ a+1 }, {f( b ,c )} {{}}\"+'c';"),
           "let s = f\"{a + 1}, {f(b, c)} {{}}\" + 'c';\n");
  // A text never breaks inside.
  std::string name(40, 'x');
  CHECK_EQ(formatted("print(f\"{" + name + " + " + name + "} and {" + name + "}\", 1);"),
           "print(\n  f\"{" + name + " + " + name + "} and {" + name + "}\",\n  1,\n);\n");
}

TEST(format_tuples) {
  CHECK_EQ(formatted("let (a,b)=( 1 , 2 );( a , b )=(b,a);for i,(k,v) in e{print(k, v . 0 . 1);}"),
           "let (a, b) = (1, 2);\n(a, b) = (b, a);\nfor i, (k, v) in e { print(k, v.0.1); }\n");
  CHECK_EQ(formatted("fn f(p:( int,int ))->( int,string )? { return Some( (1,\"a\") ); }"),
           "fn f(p: (int, int)) -> (int, string)? { return Some((1, \"a\")); }\n");
  std::string name(40, 'x');
  CHECK_EQ(formatted("let t: (" + name + ", " + name + ", int) = f();"),
           "let t: (\n  " + name + ",\n  " + name + ",\n  int,\n) = f();\n");
  CHECK_EQ(formatted("print(p . 0 [ 1 ], p.1( 2 ), p.2.0 [3]);"), "print(p.0[1], p.1(2), p.2.0[3]);\n");
}

TEST(format_needs_valid_syntax) {
  std::string message;
  try {
    format(Source{"test", "let x = ;"});
  } catch (const CompileError& error) {
    message = error.what();
  }
  CHECK(!message.empty());
}
