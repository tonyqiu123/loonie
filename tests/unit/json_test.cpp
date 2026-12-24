#include "json.h"

#include "test.h"

using loonie::Json;

namespace {

std::string again(std::string_view text) { return Json::parse(text).dump(); }

std::string problem(std::string_view text) {
  try {
    Json::parse(text);
    return "";
  } catch (const loonie::JsonError& error) {
    return error.what();
  }
}

}  // namespace

TEST(json_round_trip) {
  CHECK_EQ(again(R"( { "a" : [1, -2, 3.5, true, false, null], "b": {} , "c" : [] } )"),
           R"({"a":[1,-2,3.5,true,false,null],"b":{},"c":[]})");
  CHECK_EQ(again("9223372036854775807"), "9223372036854775807");
  CHECK_EQ(again("1e3"), "1000");
}

TEST(json_strings) {
  CHECK_EQ(Json::parse(R"("a\"b\\c\/\n\tA")").asString(), "a\"b\\c/\n\tA");
  CHECK_EQ(Json::parse(R"("é € 😀")").asString(), "é € 😀");
  CHECK_EQ(Json("tab\t bell\a \"q\"").dump(), R"("tab\t bell\u0007 \"q\"")");
}

TEST(json_lookup) {
  Json value = Json::parse(R"({"position":{"line":3}})");
  CHECK_EQ(value["position"]["line"].asInt(), 3);
  CHECK(value["missing"]["line"].isNull());
}

TEST(json_errors) {
  CHECK_EQ(problem("[1, 2"), "JSON: expected ']' at byte 5");
  CHECK_EQ(problem("{\"a\" 1}"), "JSON: expected ':' at byte 5");
  CHECK_EQ(problem("\"abc"), "JSON: unclosed string at byte 4");
  CHECK_EQ(problem("1 2"), "JSON: text after the end at byte 2");
  CHECK_EQ(problem("nope"), "JSON: expected a value at byte 0");
  CHECK_EQ(problem(std::string(1000, '[')), "JSON: nested too deeply at byte 201");
}
