#include "native/x64_places.h"

#include <algorithm>
#include <format>
#include <iterator>
#include <map>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>

#include "native/x64_length.h"

// The processor reads code by cache lines of 64 bytes, and has to start over at the head of a loop
// in every round. Measured with each loop at sixteen places, on seven processors:
//
// A loop that fits into one line should not cross into the next. On a Xeon 6975P-C, a loop of 26
// bytes took 85% longer when it did, and on an EPYC 7763 and a 9V74 28%.
//
// A straight loop that is a little longer should not start with the line. On an EPYC 9V45, one of
// 75 bytes took 43% longer from the first 12 bytes than from any other place, and on a 7763 one of
// 81 bytes 39%. A start at byte 16 was good on all of them, as long as the loop then ends in the
// second line.
//
// Longer straight loops should not need one line more than they have to. For those with several
// ways or calls, no place was good on every processor, and they start more often, so what is put
// in front of them costs more.

namespace loonie::native {
namespace {

constexpr int kLineBytes = 64;
constexpr int kGoodStart = 16;
constexpr int kLongestShortJump = 127;
constexpr int kLongJumpBytes = 4;  // more than a short one

bool isLabel(const ir::Line& line) { return !line.text.starts_with(' '); }
bool isJump(const ir::Line& line) { return line.text.starts_with("  j"); }

std::string_view targetOf(const ir::Line& jump) {
  return std::string_view(jump.text).substr(jump.text.rfind(' ') + 1);
}
bool isLabelOf(const ir::Line& line, std::string_view target) {
  return line.text.size() == target.size() + 1 && line.text.starts_with(target);
}

struct Loop {
  size_t first;  // its label
  size_t last;   // the last jump back
};

// Those without another loop inside.
std::vector<Loop> findInnerLoops(const std::vector<ir::Line>& lines) {
  std::unordered_map<std::string_view, size_t> labels;  // so far
  std::map<size_t, size_t> lastJump;
  for (size_t i = 0; i < lines.size(); ++i) {
    std::string_view text = lines[i].text;
    if (isLabel(lines[i])) {
      labels[text.substr(0, text.size() - 1)] = i;
    } else if (isJump(lines[i])) {
      if (auto head = labels.find(targetOf(lines[i])); head != labels.end()) {
        lastJump[head->second] = i;
      }
    }
  }
  std::vector<Loop> loops;
  for (auto loop = lastJump.begin(); loop != lastJump.end(); ++loop) {
    bool isInner = true;
    for (auto other = std::next(loop); other != lastJump.end() && other->first < loop->second;
         ++other) {
      isInner &= other->second > loop->second;
    }
    if (isInner) loops.push_back({loop->first, loop->second});
  }
  return loops;
}

// Whether a jump that leaves the loop is a long one.
bool isLong(const std::vector<ir::Line>& lines, size_t jump) {
  std::string_view target = targetOf(lines[jump]);
  int distance = 0;
  for (size_t i = jump + 1; i < lines.size() && distance <= kLongestShortJump; ++i) {
    if (isLabelOf(lines[i], target)) return false;
    if (!isLabel(lines[i])) distance += lengthOf(lines[i].text);
  }
  return true;
}

std::vector<std::string> directivesFor(const std::vector<ir::Line>& lines, const Loop& loop) {
  int bytes = 0;
  bool isStraight = true;
  for (size_t i = loop.first + 1; i <= loop.last; ++i) {
    if (isLabel(lines[i])) {
      isStraight = false;
      continue;
    }
    bytes += lengthOf(lines[i].text);
    if (isJump(lines[i]) && i != loop.last && isLong(lines, i)) bytes += kLongJumpBytes;
  }
  if (bytes > kLineBytes && !isStraight) return {};
  if (bytes > kLineBytes && bytes <= 2 * kLineBytes - kGoodStart) {
    return {"  .p2align 6", "  nop", "  .p2align 4"};
  }
  // To the next line, if the loop would end in one more than it has to. That is so if fewer bytes
  // are left in this one than the loop has in its last.
  int inLastLine = (bytes - 1) % kLineBytes + 1;
  if (inLastLine == 1) return {};
  return {std::format("  .p2align 6,,{}", inLastLine - 1)};
}

}  // namespace

void placeLoops(std::vector<ir::Line>& lines) {
  std::vector<Loop> loops = findInnerLoops(lines);
  // From the back, so that the others stay where they are.
  for (auto loop = loops.rbegin(); loop != loops.rend(); ++loop) {
    // They belong to the same place in the program as the first instruction.
    ir::Line line = *std::find_if_not(lines.begin() + loop->first, lines.end(), isLabel);
    std::vector<ir::Line> directives;
    for (std::string& text : directivesFor(lines, *loop)) {
      line.text = std::move(text);
      directives.push_back(line);
    }
    lines.insert(lines.begin() + loop->first, directives.begin(), directives.end());
  }
}

}  // namespace loonie::native
