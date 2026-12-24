// Tests for the peephole exercise in docs/YOUR_TURN.md. CTest runs them only when
// the build is configured with -DLOONIE_COMPARE_CONSTANT=ON.
#include <sstream>

#include "session.h"
#include "test.h"

using namespace loonie;

namespace {

// The bytecode of `fn f(n: int)` with one comparison in it.
std::string compiled(const std::string& condition) {
  std::ostringstream out;
  Session session({}, out);
  session.compile(std::make_shared<const Source>(
      Source{"test", "fn f(n: int) { if " + condition + " { f(n); } }"}));
  return disassemble(*session.program().functions.at(0), session.program());
}

bool isFused(const std::string& condition) {
  std::string code = compiled(condition);
  return code.find("JUMP_LT_INT") != std::string::npos &&
         code.find("LOAD_INT") == std::string::npos;
}

}  // namespace

// Step 1 to 4: one rule for `n < constant`.
TEST(your_turn_compare_less_than) {
  CHECK(isFused("n < 2"));
  CHECK(isFused("n < -128"));
  CHECK(isFused("n < 127"));
  CHECK(isFused("!(n < 2)"));
}

TEST(your_turn_compare_needs_a_small_constant) {
  CHECK(!isFused("n < 128"));
  CHECK(!isFused("n < -129"));
  CHECK(!isFused("n < n"));
}

// Step 5: the same instruction for the other three comparisons.
TEST(your_turn_compare_other_directions) {
  CHECK(isFused("n <= 5"));
  CHECK(isFused("n > 5"));
  CHECK(isFused("n >= 5"));
  CHECK(isFused("5 > n"));
  CHECK(!isFused("n <= 127"));
}
