// Places in a text. The compiler counts lines and bytes from 1. The protocol counts
// lines from 0, and columns in the units of UTF-16, which is what editors agreed on.
#pragma once

#include <string_view>
#include <vector>

#include "json.h"
#include "source.h"

namespace loonie::lsp {

class Positions {
 public:
  // Keeps pointing into `text`.
  explicit Positions(std::string_view text);

  // Between places of the compiler and offsets in the text.
  size_t offset(int line, int column) const;
  size_t offset(Loc loc) const { return offset(loc.line, loc.column); }

  // Between offsets and {line, character}. Places behind the end of a line or of the
  // text move back to that end.
  size_t offset(const Json& position) const;
  Json position(size_t offset) const;

  Json range(size_t begin, size_t end) const;
  Json range(Loc loc) const { return range(offset(loc), offset(loc) + loc.length); }
  Json range(const Range& range) const;
  std::string_view text(const Range& range) const;
  // The other way. Both offsets are in one line.
  Loc loc(size_t begin, size_t end) const;

 private:
  size_t lineEnd(size_t line) const;

  std::string_view text_;
  std::vector<size_t> lines_;  // where each line starts
};

}  // namespace loonie::lsp
