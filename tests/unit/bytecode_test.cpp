#include "bytecode_file.h"

#include <random>
#include <sstream>

#include "session.h"
#include "test.h"

using namespace loonie;

namespace {

std::string save(const std::string& code) {
  std::ostringstream out;
  Session session({}, out);
  const Proto* script = session.compile(session.add("test", code));
  return writeBytecode(session.program(), *script);
}

std::string run(const std::string& bytecode) {
  std::ostringstream out;
  LoadedProgram loaded = readBytecode(bytecode);
  VM(loaded.program, out, {}).run(*loaded.script);
  return out.str();
}

bool isRefused(const std::string& bytecode) {
  try {
    readBytecode(bytecode);
    return false;
  } catch (const BadBytecode&) {
    return true;
  }
}

const std::string kProgram = R"(
  enum Shape { Circle(float), Square(int, int), Nothing }
  struct Named { name: string, shape: Shape, next: Named? }
  let count = 100000;
  let more = fn() -> int { count += 1; return count; };
  let last = Named("", Square(1, 2), None);
  let all = [Named("a b", Circle(-0.5), None), Named("\n", Nothing, Some(last))];
  let map: Map<string, char> = Map.new();
  map["x"] = 'c';
  print(all, more(), map, 1e300 * 1e10);
)";

}  // namespace

TEST(bytecode_runs_from_a_file) {
  std::string text = save(kProgram);
  CHECK_EQ(run(text),
           "[Named(name: \"a b\", shape: Circle(-0.5), next: None), "
           "Named(name: \"\\n\", shape: Nothing, next: Some(Named(name: \"\", "
           "shape: Square(1, 2), next: None)))] 100001 {\"x\": 'c'} inf\n");
}

TEST(bytecode_refuses_what_is_not_complete) {
  std::string text = save("print(1);");
  CHECK(isRefused(""));
  CHECK(isRefused("print(1);"));
  CHECK(isRefused(text + "x"));
  for (size_t size = 0; size < text.size(); size += 97) CHECK(isRefused(text.substr(0, size)));
  CHECK(isRefused(text.substr(0, text.size() - 1)));
}

TEST(bytecode_refuses_numbers_that_refer_to_nothing) {
  std::string text = save("print(1);");
  auto change = [&](const std::string& from, const std::string& to) {
    size_t place = text.rfind(from);
    CHECK(place != std::string::npos);
    return text.substr(0, place) + to + text.substr(place + from.size());
  };
  CHECK(isRefused(change("LOAD_INT 1", "LOAD_INT 200")));   // a register
  CHECK(isRefused(change("LOAD_INT 1 1", "LOAD_INT 1 40000")));
  CHECK(isRefused(change("LOAD_INT 1 1 0", "LOAD_INT 1 1 1")));
  CHECK(isRefused(change("PRINT 1 0", "PRINT 1 7")));       // a type
  CHECK(isRefused(change("LOAD_INT", "LOAD")));
  CHECK(isRefused(change("types 1", "types 2000000000")));
  CHECK(isRefused(change("RETURN_VOID 0", "JUMP 1")));
  CHECK(isRefused(change("RETURN_VOID", "PUSH")));          // runs past the end
}

// Reading must never crash, whatever the file says.
TEST(bytecode_survives_damage) {
  std::string text = save(kProgram);
  size_t start = text.find("\ntypes ");  // the sources in front of it are only text
  std::mt19937 random(1);
  for (int round = 0; round < 300; ++round) {
    std::string damaged = text;
    for (int i = 0; i < 3; ++i) {
      size_t place = start + random() % (text.size() - start);
      damaged[place] = " \n0129-:x"[random() % 9];
    }
    isRefused(damaged);
  }
}
