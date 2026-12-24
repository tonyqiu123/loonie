// Errors that stop a running program. The VM and the runtime of compiled programs
// share this file, so both print the same words.
#pragma once

#include <cstdint>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include "source.h"

namespace loonie {

// A run-time error with the calls that led to it, innermost first.
class RuntimeError : public std::runtime_error {
 public:
  static constexpr size_t kEnds = 8;  // a long trace shows this many calls from each end

  struct Entry {
    std::string function;
    std::shared_ptr<const Source> source;
    Loc loc;
  };

  // If `hidden` is not 0, `trace` has only the two ends, and that many calls between
  // them were left out.
  RuntimeError(const std::string& message, std::vector<Entry> trace, size_t hidden = 0)
      : std::runtime_error(message), trace(std::move(trace)), hidden(hidden) {}

  std::string format() const;

  std::vector<Entry> trace;
  size_t hidden;
};

namespace message {

inline constexpr const char* kStackOverflow = "stack overflow";
inline constexpr const char* kDivisionByZero = "division by zero";
inline constexpr const char* kPopFromEmpty = "pop from an empty array";
inline constexpr const char* kReadNil = "cannot read a field of nil";
inline constexpr const char* kWriteNil = "cannot set a field of nil";
std::string floatTooBig(double value);
std::string usedTooEarly(std::string_view variable);
std::string assignedTooEarly(std::string_view variable);
std::string negativeLength(int64_t length);
std::string badChar(int64_t value);
std::string badIndex(int64_t index, int64_t length, std::string_view what);
std::string badSlice(int64_t from, int64_t to, int64_t length, std::string_view what);

}  // namespace message

}  // namespace loonie
