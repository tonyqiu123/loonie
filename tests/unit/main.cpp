// Usage: unit_tests [prefix]. Runs the tests whose name starts with the prefix.
#include "test.h"

int main(int argc, char** argv) {
  std::string prefix = argc > 1 ? argv[1] : "";
  int count = 0;
  for (const auto& test : test::cases()) {
    if (!test.name.starts_with(prefix)) continue;
    int before = test::failures;
    try {
      test.body();
    } catch (const std::exception& error) {
      ++test::failures;
      std::cout << "unexpected exception: " << error.what() << "\n";
    }
    if (test::failures != before) std::cout << "FAILED " << test.name << "\n";
    ++count;
  }
  std::cout << count << " tests, " << test::failures << " failed checks\n";
  return count == 0 || test::failures > 0;
}
