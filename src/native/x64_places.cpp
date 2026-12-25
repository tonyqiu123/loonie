#include "native/x64_places.h"

#include <algorithm>
#include <format>
#include <iterator>
#include <map>
#include <optional>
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
//
// To move a loop, something has to stand in front of it, and to run that takes time as well. On an
// EPYC 9V74, a program that runs its loop only once per call took 14 to 18% longer with 12 bytes of
// it, and a jump over them was no better. So it goes behind an unconditional jump if there is one,
// where nobody runs it. A fast loop often has one, from a condition that sends it to the old loop.
//
// There the start can be chosen to the byte, and it should be one that was measured. A loop of 57
// bytes also fits into its line from byte 5, but took 35 to 42% longer there on five Xeons than
// from any of the places next to it. For the straight loops that are a little longer, byte 28 was
// as good as 16 on average and better in the worst case.

namespace loonie::native {
namespace {

constexpr int kLineBytes = 64;
constexpr int kGoodStart = 16;
constexpr int kBestStart = 28;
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

// Where in a line a loop should start, counted from 0.
struct Window {
  int first, last;
  int best;  // if it costs nothing to choose
};

std::optional<Window> goodStarts(const std::vector<ir::Line>& lines, const Loop& loop) {
  int bytes = 0;
  bool isStraight = true;
  for (size_t i = loop.first + 1; i <= loop.last; ++i) {
    if (isLabel(lines[i])) {
      isStraight = false;
    } else {
      bytes += lengthOf(lines[i].text);
      if (isJump(lines[i]) && i != loop.last && isLong(lines, i)) bytes += kLongJumpBytes;
    }
    if (bytes > kLineBytes && !isStraight) return std::nullopt;
  }
  if (bytes > kLineBytes && bytes <= 2 * kLineBytes - kGoodStart) {
    int last = 2 * kLineBytes - bytes;
    return Window{kGoodStart, last, std::min(kBestStart, last)};
  }
  int inLastLine = (bytes - 1) % kLineBytes + 1;
  if (inLastLine == 1) return std::nullopt;  // any start is as good
  return Window{0, kLineBytes - inLastLine, 0};
}

// A place in front of a loop that nothing falls through to.
struct Gap {
  size_t line;  // the first one behind it
  int bytes;    // from there to the loop
};

std::optional<Gap> findGap(const std::vector<ir::Line>& lines, const Loop& loop) {
  int bytes = 0;
  for (size_t i = loop.first; i-- > 0;) {
    std::string_view text = lines[i].text;
    if (text.starts_with("  jmp ") || text == "  ret" || text == "  ud2") return Gap{i + 1, bytes};
    if (isJump(lines[i]) || text.starts_with("  .")) break;
    if (!isLabel(lines[i])) bytes += lengthOf(text);
  }
  return std::nullopt;
}

// Directives for a gap `bytes` in front of a loop.
std::vector<std::string> fillGap(int bytes, Window good) {
  int more = (good.best + kLineBytes - bytes % kLineBytes) % kLineBytes;
  if (more == 0) return {"  .p2align 6"};  // GNU as warns about a space of 0 bytes
  return {"  .p2align 6", std::format("  .space {}, 0x90", more)};
}

// Directives for right in front of the loop. The processor has to run what they put there.
std::vector<std::string> fillInFront(Window good) {
  if (good.first == kGoodStart) return {"  .p2align 6", "  nop", "  .p2align 4"};
  return {std::format("  .p2align 6,,{}", kLineBytes - good.last - 1)};
}

}  // namespace

void placeLoops(std::vector<ir::Line>& lines) {
  std::vector<Loop> loops = findInnerLoops(lines);
  // From the back, so that the others stay where they are.
  for (auto loop = loops.rbegin(); loop != loops.rend(); ++loop) {
    std::optional<Window> good = goodStarts(lines, *loop);
    if (!good) continue;
    std::optional<Gap> gap = findGap(lines, *loop);
    auto place = lines.begin() + (gap ? gap->line : loop->first);
    // They belong to the same place in the program as the next instruction.
    ir::Line line = *std::find_if_not(place, lines.end(), isLabel);
    std::vector<ir::Line> directives;
    for (std::string& text : gap ? fillGap(gap->bytes, *good) : fillInFront(*good)) {
      line.text = std::move(text);
      directives.push_back(line);
    }
    lines.insert(place, directives.begin(), directives.end());
  }
}

}  // namespace loonie::native
