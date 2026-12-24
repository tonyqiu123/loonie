#include "explain.h"

#include "explain_native.h"
#include "opt/pipeline.h"
#include "register_use.h"
#include "session.h"
#include "test.h"

using namespace loonie;

namespace {

std::string list(const std::vector<Reg>& registers) {
  std::string out;
  for (Reg reg : registers) out += (out.empty() ? "" : " ") + std::to_string(reg);
  return out;
}

// "OP reads / writes / live" for each instruction of the first function.
std::string useOf(const std::string& text) {
  Session session({.peephole = true}, std::cout);
  session.compile(session.add("test", text));
  const Proto& proto = *session.program().functions[0];
  std::string out;
  size_t i = 0;
  for (const RegisterUse& use : registerUse(proto, session.program())) {
    out += std::string(opName(proto.code[i++].op())) + " " + list(use.reads) + " / " +
           list(use.writes) + " / " + list(use.liveAfter) + "\n";
  }
  return out;
}

const Json& stage(const Json& result, size_t index) { return result["stages"].asArray()[index]; }

}  // namespace

TEST(registers_loop) {
  // The parameter stays alive around the loop, because the test reads it again.
  CHECK_EQ(useOf("fn f(n: int) -> int { let i = 0; while i < n { i = i + 1; } return i; }"),
           "LOAD_INT  / 1 / 0 1\n"
           "JUMP  /  / 0 1\n"
           "ADD_INT 1 / 1 / 0 1\n"
           "JUMP_LT_I 1 0 /  / 0 1\n"
           "JUMP  /  / 0 1\n"
           "RETURN 1 /  / \n");
}

TEST(registers_call) {
  // The result of a call is written after the arguments are read, so register 0
  // is still needed between the two words of the call.
  CHECK_EQ(useOf("fn f(n: int) -> int { return f(n); }"),
           "CALL_FN  / 1 / 0\n"
           "ARGS 0 /  / 1\n"
           "RETURN 1 /  / \n");
}

TEST(registers_closure) {
  // Creating a closure reads the registers it captures.
  CHECK_EQ(useOf("fn f(n: int) -> fn() -> int { return fn() -> int { return n; }; }"),
           "CLOSURE 0 / 1 / 1\n"
           "RETURN 1 /  / \n");
}

TEST(explain_stages) {
  Json result = explain(Source{"test", "let x = 1 + 2;\nprint(x);\n"});
  CHECK_EQ(result["diagnostics"].dump(), "[]");
  CHECK_EQ(result["stages"].asArray().size(), 5u);
  CHECK_EQ(stage(result, 0)["id"].asString(), "tokens");
  CHECK_EQ(stage(result, 0)["versions"].asArray()[0]["tokens"].asArray()[0].dump(),
           R"({"at":[1,1,3],"kind":"keyword","text":"let"})");
  const Json& tree = stage(result, 1)["versions"];
  CHECK_EQ(tree.asArray().size(), 3u);
  CHECK_EQ(tree.asArray()[0]["tree"].asArray()[1].dump(),
           R"({"at":[1,11,1],"depth":1,"text":"Binary +","type":"int"})");
  // Folding leaves nothing of the first line but the value in the second.
  CHECK_EQ(tree.asArray()[2]["tree"].asArray().size(), 2u);
  const Json& code = stage(result, 2)["versions"].asArray()[1]["functions"].asArray()[0];
  CHECK_EQ(code["rows"].asArray()[0].dump(),
           R"({"label":"0","text":"LOAD_INT","operands":"r1, 3","note":"",)"
           R"("reads":[],"writes":[1],"live":[1],"at":[2,7,1]})");
}

TEST(explain_native_stages) {
  Json result = explain(Source{"test", "fn f(n: int) -> int {\n  return n + 1;\n}\nprint(f(len(str(clock()))));\n"});
  const Json& ir = stage(result, 3);
  const Json& lowered = ir["versions"].asArray()[0];
  CHECK_EQ(lowered["title"].asString(), "lower");
  CHECK_EQ(lowered["functions"].asArray()[0]["note"].asString(), "(i64) -> i64, 1 block");
  const Json::Array& rows = lowered["functions"].asArray()[0]["rows"].asArray();
  CHECK_EQ(rows[0].dump(), R"({"block":"b0"})");
  CHECK_EQ(rows[5].dump(),
           R"({"at":[2,12,1],"result":"%4: i64","text":"add","operands":"%2, %3"})");
  for (const Json& version : ir["versions"].asArray()) CHECK(!version["note"].asString().empty());
  // There is no loop to move anything out of.
  CHECK(ir["idle"].dump().find("licm") != std::string::npos);

  const Json& assembly = stage(result, 4);
  CHECK(assembly["alternatives"].asBool());
  const Json& arm64 = assembly["versions"].asArray()[0]["functions"].asArray()[0];
  CHECK(arm64.dump().find(R"({"at":[2,12,1],"text":"add","operands":"x0, x0, #1"})") !=
        std::string::npos);
}

TEST(explain_imported_functions) {
  // Comparing arrays calls a function of the prelude. It comes last, and its places are not
  // places in this text.
  Json result = explain(Source{"test", "print([1] == [2]);\n"});
  for (size_t index : {2, 3, 4}) {
    for (const Json& version : stage(result, index)["versions"].asArray()) {
      const Json::Array& functions = version["functions"].asArray();
      CHECK(functions.front().dump().find("\"at\":[1,") != std::string::npos);
      CHECK(functions.front().dump().find("\"imported\"") == std::string::npos);
      if (functions.size() < 2) continue;  // it was inlined
      CHECK(functions.back()["imported"].asBool());
      CHECK(functions.back().dump().find("\"at\"") == std::string::npos);
    }
  }
  CHECK_EQ(stage(result, 2)["versions"].asArray()[0]["functions"].asArray().size(), 2u);

  Json importing = explain(Source{"test", "import std.math;\nprint(math.gcd(12, 18));\n"});
  const Json::Array& functions = stage(importing, 2)["versions"].asArray()[0]["functions"].asArray();
  CHECK_EQ(functions.front()["name"].asString(), "script");
  CHECK(functions.back()["imported"].asBool());
}

TEST(explain_shared_arms) {
  auto noteOf = [](std::string text) {
    Json stages = explain(Source{"test", std::move(text)});
    return stages["stages"].asArray()[1]["versions"].asArray()[0]["note"].asString();
  };
  std::string note = noteOf("match Some(1) { None | Some(2) => print(1), _ => print(2) }");
  CHECK(note.find("Leave 0") != std::string::npos);
  CHECK(noteOf("print(1);").find("Leave") == std::string::npos);
}

TEST(explain_passes_have_notes) {
  for (const std::string& pass : opt::passNames()) {
    if (passNote(pass).empty()) throw std::runtime_error("no note for the pass " + pass);
  }
}

// The place of the refusal can be in a file of the library, and it is no mistake anyway.
TEST(explain_refusal_is_no_error) {
  Json result = explain(Source{"test", "assert(true, \"always\");"});
  CHECK_EQ(result["diagnostics"].dump(), "[]");
  CHECK_EQ(result["refused"].asString(), "'panic' is not supported by the native backend yet");
  CHECK_EQ(stage(result, 2)["versions"].asArray().size(), 2u);
  for (size_t native : {3, 4}) CHECK_EQ(stage(result, native)["versions"].asArray().size(), 0u);
  CHECK_EQ(explain(Source{"test", "print(1);"})["refused"].asString(), "");
}

TEST(explain_error_keeps_earlier_stages) {
  Json result = explain(Source{"test", "let x = 1 + true;"});
  CHECK_EQ(result["diagnostics"].asArray()[0].dump(),
           R"({"code":"E302","at":[1,11,1],"message":"operator '+' cannot combine int and bool",)"
           R"("help":"","labels":[]})");
  CHECK_EQ(stage(result, 0)["versions"].asArray().size(), 1u);
  CHECK_EQ(stage(result, 1)["versions"].asArray().size(), 0u);
  for (size_t later : {2, 3, 4}) CHECK_EQ(stage(result, later)["versions"].asArray().size(), 0u);
  result = explain(Source{"test", "let x = #;"});
  CHECK_EQ(stage(result, 0)["versions"].asArray().size(), 0u);
}
