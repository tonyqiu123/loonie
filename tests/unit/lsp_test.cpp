#include <sstream>

#include "check/builtins.h"
#include "lsp/builtin_help.h"
#include "lsp/connection.h"
#include "lsp/positions.h"
#include "lsp/server.h"
#include "lsp/uri.h"
#include "test.h"

using namespace loonie;

namespace {

// An editor with one open file.
class Editor {
 public:
  explicit Editor(const std::string& text) {
    notify("textDocument/didOpen",
           Json::Object{{"textDocument", Json::Object{{"uri", kUri}, {"text", text}}}});
  }

  void notify(std::string method, Json params) {
    server_.handle(Json::Object{{"method", std::move(method)}, {"params", std::move(params)}});
  }

  Json ask(std::string method, Json::Object params = {}) {
    params.push_back({"textDocument", Json::Object{{"uri", kUri}}});
    server_.handle(Json::Object{
        {"id", 7}, {"method", std::move(method)}, {"params", std::move(params)}});
    return sent_.back();
  }

  const Json& last() const { return sent_.back(); }

  static constexpr const char* kUri = "file:///test.loonie";

 private:
  std::vector<Json> sent_;
  lsp::Server server_{[this](const Json& message) { sent_.push_back(message); }};
};

std::string show(const Json& position) {
  return std::to_string(position["line"].asInt()) + ":" +
         std::to_string(position["character"].asInt());
}
std::string showRange(const Json& range) { return show(range["start"]) + "-" + show(range["end"]); }

}  // namespace

TEST(lsp_messages) {
  std::stringstream wire;
  lsp::writeMessage(wire, Json::Object{{"id", 1}});
  CHECK_EQ(wire.str(), "Content-Length: 8\r\n\r\n{\"id\":1}");
  wire << "Content-Type: x\r\nContent-Length: 2\r\n\r\n[]";
  CHECK_EQ(lsp::readMessage(wire)->dump(), "{\"id\":1}");
  CHECK_EQ(lsp::readMessage(wire)->dump(), "[]");
  CHECK(!lsp::readMessage(wire));
  // A broken message does not take the next one with it.
  std::stringstream broken("Content-Length: 2\r\n\r\n{]Content-Length: 2\r\n\r\n{}");
  bool failed = false;
  try {
    lsp::readMessage(broken);
  } catch (const JsonError&) {
    failed = true;
  }
  CHECK(failed);
  CHECK_EQ(lsp::readMessage(broken)->dump(), "{}");
}

TEST(lsp_positions) {
  // Two bytes and one unit, then four bytes and two units.
  std::string text = "a\n\xc3\xa9\xf0\x9f\xa6\x86x\r\n";
  lsp::Positions positions(text);
  size_t x = text.find('x');
  CHECK_EQ(show(positions.position(x)), "1:3");
  CHECK_EQ(positions.offset(positions.position(x)), x);
  CHECK_EQ(showRange(positions.range(Loc{2, 7, 1})), "1:3-1:4");
  // Behind the end of a line, and of the text.
  CHECK_EQ(positions.offset(Json::Object{{"line", 0}, {"character", 9}}), 1u);
  CHECK_EQ(positions.offset(Json::Object{{"line", 1}, {"character", 9}}), x + 1);
  CHECK_EQ(positions.offset(Json::Object{{"line", 9}, {"character", 0}}), text.size());
}

TEST(lsp_diagnostics) {
  Editor editor("let a = 1;\nlet a = 2;\nlet b = 1 + true;\n");
  const Json& params = editor.last()["params"];
  CHECK_EQ(params["uri"].asString(), Editor::kUri);
  const Json::Array& errors = params["diagnostics"].asArray();
  CHECK_EQ(errors.size(), 2u);
  CHECK_EQ(errors[0]["code"].asString(), "E202");
  CHECK_EQ(showRange(errors[0]["range"]), "1:4-1:5");
  const Json& related = errors[0]["relatedInformation"].asArray()[0];
  CHECK_EQ(showRange(related["location"]["range"]), "0:4-0:5");
  CHECK_EQ(errors[1]["code"].asString(), "E302");

  Json change = Json::Array{Json::Object{{"text", "let a = 1;"}}};
  editor.notify("textDocument/didChange",
                Json::Object{{"textDocument", Json::Object{{"uri", Editor::kUri}}},
                             {"contentChanges", change}});
  CHECK_EQ(editor.last()["params"]["diagnostics"].dump(), "[]");
}

// The symbols of a program, one line each: name, range, names of the children.
std::string outlineOf(const std::string& text) {
  Json answer = Editor(text).ask("textDocument/documentSymbol");
  std::string outline;
  for (const Json& symbol : answer["result"].asArray()) {
    outline += symbol["name"].asString() + " " + showRange(symbol["range"]);
    for (const Json& child : symbol["children"].asArray()) outline += " " + child["name"].asString();
    outline += "\n";
  }
  return outline;
}

TEST(lsp_symbols) {
  // The broken line has no symbol, but it does not hide the others.
  CHECK_EQ(outlineOf("struct P {\n  x: int,\n}\nfn f() {\n  fn g() {}\n}\nlet y = ;\nconst N = 1;\n"),
           "P 0:0-2:1 x\nf 3:0-5:1 g\nN 7:0-7:12\n");
  CHECK_EQ(outlineOf("enum E { A, B(int) }\nimpl E {\n  fn f(self) {}\n}\n"
                     "interface I { fn g(self); }\n"),
           "E 0:0-0:20 A B\nimpl E 1:0-3:1 f\nI 4:0-4:27 g\n");
}

TEST(lsp_formatting) {
  Editor editor("let   x=1;");
  Json answer = editor.ask("textDocument/formatting");
  const Json& edit = answer["result"].asArray()[0];
  CHECK_EQ(edit["newText"].asString(), "let x = 1;\n");
  CHECK_EQ(showRange(edit["range"]), "0:0-0:10");
  CHECK(Editor("let x = ;").ask("textDocument/formatting")["result"].isNull());
}

// --- Names ---

// A program with a cursor, which is written as | in the text.
struct AtCursor {
  explicit AtCursor(std::string text)
      : cursor(text.find('|')), program(text.erase(cursor, 1)), editor(program) {}

  Json ask(const std::string& method, Json::Object params = {}) {
    params.push_back({"position", lsp::Positions(program).position(cursor)});
    return editor.ask("textDocument/" + method, std::move(params));
  }

  size_t cursor;
  std::string program;
  Editor editor;
};

std::string hoverAt(const std::string& text) {
  Json answer = AtCursor(text).ask("hover");
  if (answer["result"].isNull()) return "";
  std::string value = answer["result"]["contents"]["value"].asString();
  std::string start = "```loonie\n";
  CHECK(value.starts_with(start));
  size_t end = value.find("\n```");
  std::string comment = value.substr(end + 4);
  return value.substr(start.size(), end - start.size()) + comment;
}

TEST(lsp_hover) {
  CHECK_EQ(hoverAt("let x = [1.5];\nprint(x|);"), "x: [float]");
  CHECK_EQ(hoverAt("const N = 2;\nprint(|N);"), "const N: int");
  CHECK_EQ(hoverAt("// Twice as much.\n// Really.\nfn twice(n: int) -> int { return n * 2; }\nprint(tw|ice(1));"),
           "fn twice(n: int) -> int\nTwice as much.\nReally.\n");
  CHECK_EQ(hoverAt("fn first<T: Ordered>(items: [T]) -> T { return i|tems[0]; }"), "items: [T]");
  CHECK_EQ(hoverAt("struct P { x: int, y: [P] }\nfn f(p: |P) {}"), "struct P { x: int, y: [P] }");
  CHECK_EQ(hoverAt("struct P { x: int }\nprint(P(1).|x);"), "P.x: int");
  CHECK_EQ(hoverAt("enum E { A, B(int) }\nmatch E.B(1) { |A => {}, B(_) => {} }"), "E.A");
  CHECK_EQ(hoverAt("struct P { x: int }\nimpl P { fn go(self, n: int) {} }\nP(1).g|o(2);"), "fn go(self, n: int)");
  CHECK_EQ(hoverAt("import std.math;\nprint(math.g|cd(1, 2));").substr(0, 28), "fn gcd(a: int, b: int) -> in");
  CHECK_EQ(hoverAt("interface Sha|pe { fn area(self) -> float; }"), "interface Shape");
  CHECK_EQ(hoverAt("let x = 1; print(1 |+ x);"), "");
  CHECK_EQ(hoverAt("for (k, v) in [(1, \"a\")] { print(|v); }"), "v: string");
  // The rest of the program has a syntax error, which must not matter.
  CHECK_EQ(hoverAt("let x = 1;\nlet y = ;\nprint(|x);"), "x: int");
}

// The places that an answer has, such as "0:4-0:5 1:6-1:7".
std::string placesIn(const Json& list) {
  std::string places;
  for (const Json& item : list.asArray()) {
    places += (places.empty() ? "" : " ") + showRange(item["range"]);
  }
  return places;
}

TEST(lsp_definition) {
  Json answer = AtCursor("let x = 1;\n{ let x = 2; print(|x); }").ask("definition");
  CHECK_EQ(showRange(answer["result"]["range"]), "1:6-1:7");
  CHECK_EQ(answer["result"]["uri"].asString(), Editor::kUri);
  // The library is part of the compiler, and no file that an editor could open.
  CHECK(AtCursor("import std.math;\nprint(math.|gcd(1, 2));").ask("definition")["result"].isNull());
}

TEST(lsp_hover_on_builtins) {
  CHECK_EQ(hoverAt("print(s|qrt(2.0));"), "fn sqrt(x: float) -> float\nThe square root.");
  CHECK_EQ(hoverAt("struct P { x: int }\nimpl P { fn len(self) -> int { return 1; } }\n"
                   "print(P(1).l|en());"),
           "fn len(self) -> int");
  // Every one has its help.
  for (const BuiltinInfo& builtin : kBuiltins) CHECK(lsp::helpFor(spelling(builtin.id)));
}

TEST(lsp_references) {
  AtCursor at("enum Shape { Dot }\nlet s: Sha|pe = Shape.Dot;\nmatch s { Shape.Dot => {} }");
  Json context = Json::Object{{"includeDeclaration", true}};
  CHECK_EQ(placesIn(at.ask("references", {{"context", context}})["result"]),
           "0:5-0:10 1:7-1:12 1:15-1:20 2:10-2:15");
  context = Json::Object{{"includeDeclaration", false}};
  CHECK_EQ(placesIn(at.ask("references", {{"context", context}})["result"]),
           "1:7-1:12 1:15-1:20 2:10-2:15");
}

// The program after a rename, or why it was refused.
std::string renamed(const std::string& text, const std::string& name) {
  AtCursor at(text);
  Json answer = at.ask("rename", {{"newName", name}});
  if (!answer["error"].isNull()) return answer["error"]["message"].asString();
  const Json::Array& edits = answer["result"]["changes"][Editor::kUri].asArray();
  lsp::Positions positions(at.program);
  std::string out = at.program;
  for (auto edit = edits.rbegin(); edit != edits.rend(); ++edit) {
    size_t begin = positions.offset((*edit)["range"]["start"]);
    size_t end = positions.offset((*edit)["range"]["end"]);
    out.replace(begin, end - begin, (*edit)["newText"].asString());
  }
  return out;
}

TEST(lsp_rename) {
  CHECK_EQ(renamed("let a = 1;\nfn f(b: int) -> int { return |a + b; }\nprint(f\"{a}\");", "total"),
           "let total = 1;\nfn f(b: int) -> int { return total + b; }\nprint(f\"{total}\");");
  CHECK_EQ(renamed("struct P|<T> { x: T }\nimpl<T> P<T> { fn new(x: T) -> P<T> { return P(x); } }\n"
                   "let p = P.new(1);\nmatch p { P(_) => {} }", "Point"),
           "struct Point<T> { x: T }\nimpl<T> Point<T> { fn new(x: T) -> Point<T> { return Point(x); } }\n"
           "let p = Point.new(1);\nmatch p { Point(_) => {} }");
  // Self is not one of the names of the interface.
  CHECK_EQ(renamed("interface |A { fn f(self) -> Self; }\nfn g<T: A>(x: T) {}", "Better"),
           "interface Better { fn f(self) -> Self; }\nfn g<T: Better>(x: T) {}");
  // A field, but not the variable of the same name.
  CHECK_EQ(renamed("struct P { x: int }\nlet x = 1;\nprint(P(x).|x, x);", "y"),
           "struct P { y: int }\nlet x = 1;\nprint(P(x).y, x);");
}

TEST(lsp_rename_in_tuples) {
  CHECK_EQ(renamed("let (a, |b) = (1, 2);\n(a, b) = (b, a);\nprint((a, b).1);", "c"),
           "let (a, c) = (1, 2);\n(a, c) = (c, a);\nprint((a, c).1);");
}

TEST(lsp_rename_refused) {
  CHECK_EQ(renamed("let |a = 1;", "1a"), "'1a' is not a name");
  CHECK_EQ(renamed("let |a = 1;", "if"), "'if' is not a name");
  CHECK_EQ(renamed("let |a = 1;\nlet b = 2;", "b"),
           "with the name 'b' the program has an error: 'b' is already declared in this scope");
  // It would still compile, but print the wrong one.
  CHECK_EQ(renamed("let |a = 1;\n{ let b = 2; print(a, b); }", "b"),
           "there is another 'b', and some places would mean that one");
  CHECK_EQ(renamed("print([1].|equals([2]));", "same"),
           "'equals' belongs to the standard library");
  CHECK_EQ(renamed("let a = 1 |+ 2;", "b"), "there is no name here that could be changed");
}

// The name of a file is a name like others, in expressions, types and texts.
TEST(lsp_modules) {
  std::string hover = hoverAt("import std.random as dice;\nfn f(r: d|ice.Random) {}");
  CHECK_EQ(hover.substr(0, 45), "import std.random as dice\nRandom numbers. The");
  CHECK_EQ(hoverAt("import std.math;\nlet math2 = 1;\nprint(f\"{m|ath.PI}\");").substr(0, 15),
           "import std.math");
  // A field is not a module.
  CHECK_EQ(hoverAt("import std.math;\nstruct P { math: [int] }\nprint(P([1]).ma|th.len());"),
           "P.math: [int]");
  AtCursor at("import std.math;\nprint(math.gcd(1, 2), ma|th.PI);");
  CHECK_EQ(showRange(at.ask("definition")["result"]["range"]), "0:11-0:15");
  Json context = Json::Object{{"includeDeclaration", true}};
  CHECK_EQ(placesIn(at.ask("references", {{"context", context}})["result"]),
           "0:11-0:15 1:6-1:10 1:22-1:26");
  CHECK_EQ(renamed("import std.random as di|ce;\nlet r = dice.Random.new(1);", "chance"),
           "import std.random as chance;\nlet r = chance.Random.new(1);");
  CHECK_EQ(renamed("import std.math;\nprint(m|ath.PI);", "numbers"),
           "'math' is the name of a file. To call it something else here, write import std.math as numbers;");
}

// What the editor offers, without words of the language: "x: int, y: float"
std::string completionsAt(const std::string& text) {
  Json answer = AtCursor(text).ask("completion");
  std::string out;
  for (const Json& item : answer["result"].asArray()) {
    if (item["sortText"].asString()[0] != '0') continue;
    const std::string& detail = item["detail"].asString();
    out += (out.empty() ? "" : ", ") + (detail.empty() ? item["label"].asString() : detail);
  }
  return out;
}

TEST(lsp_completion) {
  std::string point = "struct P { x: int }\nimpl P { fn go(self) {}\nfn new() -> P { return P(1); } }\n";
  CHECK_EQ(completionsAt(point + "let p = P(1);\np.|"), "fn go(self), P.x: int");
  CHECK_EQ(completionsAt(point + "let p = P(1);\nprint(p.|"), "fn go(self), P.x: int");
  CHECK_EQ(completionsAt(point + "let p = P(1);\nprint(p.x|, 2);\nprint(3);"), "fn go(self), P.x: int");
  CHECK_EQ(completionsAt(point + "let p = P.|;"), "fn new() -> P");
  CHECK_EQ(completionsAt("enum E { A, B(int) }\nlet e = E.|"), "E.A, E.B(int)");
  CHECK_EQ(completionsAt("enum E { A }\nimpl E { fn first() -> E { return A; } }\nprint(E.|"),
           "E.A, fn first() -> E");
  CHECK_EQ(completionsAt("enum E { A, B(int) }\nfn f(e: |) {}"), "enum E { A, B(int) }");
  // The names that this place can see, the inner ones first.
  CHECK_EQ(completionsAt("let a = 1;\nfn f(b: string) {\n  let a = 2.5;\n  |\n}\nlet c = 3;"),
           "a: float, b: string, fn f(b: string)");
  CHECK_EQ(completionsAt("// a comment |\nlet x = 1;"), "");
  CHECK_EQ(completionsAt("import std.math as m;\nlet x = 1;\nprint(|);"), "import std.math as m, x: int");
  CHECK_EQ(completionsAt("struct P { x: int, _y: int }\nfn f(p: |) {}"), "struct P { x: int, ... }");
  CHECK(completionsAt("import std.|").starts_with("import std.heap, import std.io, "));
}

TEST(lsp_completion_of_words) {
  std::string all = AtCursor("|").ask("completion").dump();
  CHECK(all.find("\"label\":\"while\"") != std::string::npos);
  CHECK(all.find("\"label\":\"print\"") != std::string::npos);
  std::string members = AtCursor("print([1].|)").ask("completion").dump();
  CHECK(members.find("\"label\":\"while\"") == std::string::npos);
  CHECK(members.find("\"label\":\"equals\"") != std::string::npos);
  CHECK_EQ(AtCursor("let s = \"|\";").ask("completion")["result"].dump(), "[]");
}

TEST(lsp_uris) {
  CHECK_EQ(lsp::pathOf("file:///a%20b/%C3%A9.loonie"), "/a b/\xc3\xa9.loonie");
  CHECK_EQ(lsp::uriOf("/a b/\xc3\xa9.loonie"), "file:///a%20b/%C3%A9.loonie");
  CHECK_EQ(lsp::pathOf("untitled:Untitled-1"), "untitled:Untitled-1");
}

TEST(lsp_unknown_requests) {
  Editor editor("");
  CHECK_EQ(editor.ask("textDocument/somethingNew")["error"]["code"].asInt(), -32601);
}
