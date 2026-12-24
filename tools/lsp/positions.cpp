#include "lsp/positions.h"

#include <algorithm>

namespace loonie::lsp {
namespace {

// The number of bytes of the UTF-8 character that starts with `byte`. A byte that starts
// no character counts as one of its own.
size_t bytesOf(unsigned char byte) {
  if (byte >= 0xf0) return 4;
  if (byte >= 0xe0) return 3;
  return byte >= 0xc0 ? 2 : 1;
}

// Characters outside of the first 65536 are two units in UTF-16.
int unitsOf(unsigned char byte) { return byte >= 0xf0 ? 2 : 1; }

}  // namespace

Positions::Positions(std::string_view text) : text_(text), lines_{0} {
  for (size_t i = 0; i < text.size(); ++i) {
    if (text[i] == '\n') lines_.push_back(i + 1);
  }
}

size_t Positions::lineEnd(size_t line) const {
  size_t end = line + 1 < lines_.size() ? lines_[line + 1] - 1 : text_.size();
  if (end > lines_[line] && text_[end - 1] == '\r') --end;
  return end;
}

size_t Positions::offset(int line, int column) const {
  size_t index = std::clamp<size_t>(line, 1, lines_.size()) - 1;
  return std::min(lines_[index] + std::max(column, 1) - 1, text_.size());
}

size_t Positions::offset(const Json& position) const {
  size_t line = std::max<int64_t>(position["line"].asInt(), 0);
  if (line >= lines_.size()) return text_.size();
  int64_t units = position["character"].asInt();
  size_t end = lineEnd(line);
  size_t at = lines_[line];
  while (units > 0 && at < end) {
    units -= unitsOf(text_[at]);
    at += bytesOf(text_[at]);
  }
  return std::min(at, end);
}

Loc Positions::loc(size_t begin, size_t end) const {
  size_t line = std::ranges::upper_bound(lines_, begin) - lines_.begin() - 1;
  return {static_cast<int>(line) + 1, static_cast<int>(begin - lines_[line]) + 1,
          static_cast<int>(end - begin)};
}

Json Positions::position(size_t offset) const {
  offset = std::min(offset, text_.size());
  size_t line = std::ranges::upper_bound(lines_, offset) - lines_.begin() - 1;
  int units = 0;
  for (size_t at = lines_[line]; at < offset; at += bytesOf(text_[at])) units += unitsOf(text_[at]);
  return Json::Object{{"line", line}, {"character", units}};
}

Json Positions::range(size_t begin, size_t end) const {
  return Json::Object{{"start", position(begin)}, {"end", position(end)}};
}

Json Positions::range(const Range& range) const {
  return this->range(offset(range.begin.line, range.begin.column),
                     offset(range.end.line, range.end.column));
}

std::string_view Positions::text(const Range& range) const {
  size_t begin = offset(range.begin.line, range.begin.column);
  return text_.substr(begin, offset(range.end.line, range.end.column) - begin);
}

}  // namespace loonie::lsp
