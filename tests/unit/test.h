// A very small test framework: TEST registers a function, CHECK reports a
// failure and carries on.
#pragma once

#include <functional>
#include <iostream>
#include <string>
#include <vector>

namespace test {

struct Case {
  std::string name;
  std::function<void()> body;
};

inline std::vector<Case>& cases() {
  static std::vector<Case> all;
  return all;
}

inline int failures = 0;

struct Register {
  Register(std::string name, std::function<void()> body) {
    cases().push_back({std::move(name), std::move(body)});
  }
};

template <typename A, typename B>
void checkEqual(const A& actual, const B& expected, const char* text, const char* file, int line) {
  if (actual == expected) return;
  ++failures;
  std::cout << file << ":" << line << ": " << text << "\n  actual:   " << actual
            << "\n  expected: " << expected << "\n";
}

}  // namespace test

#define TEST(name)                                        \
  static void name();                                     \
  static const test::Register register_##name(#name, name); \
  static void name()

#define CHECK_EQ(actual, expected) \
  test::checkEqual(actual, expected, #actual, __FILE__, __LINE__)
#define CHECK(condition) CHECK_EQ(static_cast<bool>(condition), true)
