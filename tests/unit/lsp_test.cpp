#include <sstream>

#include "lsp/connection.h"
#include "lsp/positions.h"
#include "lsp/server.h"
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

TEST(lsp_unknown_requests) {
  Editor editor("");
  CHECK_EQ(editor.ask("textDocument/somethingNew")["error"]["code"].asInt(), -32601);
}
