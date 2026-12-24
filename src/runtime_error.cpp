#include "runtime_error.h"

#include <algorithm>
#include <format>

#include "diagnostics.h"
#include "value.h"

namespace loonie {

std::string RuntimeError::format() const {
  // The standard library stops a program because of how it was called, so the place to show
  // is the call.
  auto isOwn = [](const Entry& entry) { return !entry.source->name.starts_with("std/"); };
  auto found = std::ranges::find_if(trace, isOwn);
  const Entry& place = found == trace.end() ? trace[0] : *found;
  std::string out =
      formatSnippet(std::format("runtime error: {}", what()), *place.source, place.loc);
  out += "stack trace, most recent call first:\n";
  for (size_t i = 0; i < trace.size(); ++i) {
    size_t skipped = trace.size() > 2 * kEnds ? trace.size() - 2 * kEnds : 0;
    if (i == kEnds && skipped + hidden > 0) {
      out += std::format("  ... {} more calls ...\n", skipped + hidden);
      i += skipped;
    }
    const Entry& entry = trace[i];
    out += std::format("  at {} ({}:{}:{})\n", entry.function, entry.source->name, entry.loc.line,
                       entry.loc.column);
  }
  return out;
}

namespace message {

std::string floatTooBig(double value) {
  return floatToString(value) + " does not fit in an int";
}

std::string usedTooEarly(std::string_view variable) {
  return std::format("'{}' is used before its let statement has run", variable);
}

std::string assignedTooEarly(std::string_view variable) {
  return std::format("'{}' is assigned before its let statement has run", variable);
}

std::string negativeLength(int64_t length) {
  return std::format("an array cannot have length {}", length);
}

std::string badChar(int64_t value) {
  return std::format("{} is not a char, which goes from 0 to 255", value);
}

std::string badIndex(int64_t index, int64_t length, std::string_view what) {
  return std::format("index {} is out of range for {} of length {}", index, what, length);
}

std::string badSlice(int64_t from, int64_t to, int64_t length, std::string_view what) {
  return std::format("the slice {}..{} is out of range for {} of length {}", from, to, what,
                     length);
}

}  // namespace message

}  // namespace loonie
