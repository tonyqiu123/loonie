#include "diagnostics.h"

#include <algorithm>
#include <map>
#include <tuple>
#include <utility>

#include "text.h"

namespace loonie {
namespace {

// Someone who gets this many errors fixes the first ones and compiles again.
constexpr size_t kMostShown = 20;

struct Marker {
  Loc loc;
  char first, rest;  // "^~~~" under the error itself, "----" under a label
  std::string_view text;
};

// Columns count bytes, but a character outside of ASCII is several bytes and one
// column on the screen. Its later bytes start with the bits 10.
bool startsCharacter(char byte) { return (byte & 0xc0) != 0x80; }

std::string underline(std::string_view line, const Marker& marker) {
  size_t before = std::min<size_t>(marker.loc.column - 1, line.size());
  std::string out;
  for (char byte : line.substr(0, before)) {
    // Copy tabs, so the marker lines up however wide a tab is.
    if (startsCharacter(byte)) out += byte == '\t' ? '\t' : ' ';
  }
  std::string_view marked = line.substr(before, marker.loc.length);
  auto length = std::max<std::ptrdiff_t>(std::ranges::count_if(marked, startsCharacter), 1);
  out += marker.first + std::string(length - 1, marker.rest);
  if (!marker.text.empty()) out += joined(" ", marker.text);
  return out;
}

}  // namespace

std::string_view codeNumber(Code code) {
  constexpr std::string_view numbers[] = {
#define X(name, number) number,
      LOONIE_ERRORS(X)
#undef X
  };
  return numbers[static_cast<int>(code)];
}

std::vector<Diagnostic> Diagnostics::take() {
  std::stable_sort(all_.begin(), all_.end(), [](const Diagnostic& a, const Diagnostic& b) {
    return std::tie(a.loc.file, a.loc.line, a.loc.column) <
           std::tie(b.loc.file, b.loc.line, b.loc.column);
  });
  // Something that is read several times, such as the type of an impl, is wrong only once.
  auto isRepeated = [](const Diagnostic& a, const Diagnostic& b) {
    return a.message == b.message && a.loc.file == b.loc.file && a.loc.line == b.loc.line &&
           a.loc.column == b.loc.column;
  };
  all_.erase(std::unique(all_.begin(), all_.end(), isRepeated), all_.end());
  return std::exchange(all_, {});
}

void Diagnostics::throwIfAny() {
  if (!all_.empty()) throw CompileError(take());
}

CompileError::CompileError(std::vector<Diagnostic> all)
    : std::runtime_error(all.at(0).message), diagnostics(std::move(all)) {}

CompileError::CompileError(Code code, Loc loc, std::string message, std::string help)
    : CompileError(std::vector{Diagnostic{code, loc, std::move(message), std::move(help)}}) {}

namespace {

// `sourceOf` returns the source with a given file number.
template <typename SourceOf>
std::string snippet(std::string_view title, Loc loc, std::string_view help,
                    const std::vector<Diagnostic::Label>& labels, SourceOf sourceOf) {
  // By file and line. The file with the error itself comes first.
  std::multimap<std::pair<int, int>, Marker> markers;
  auto add = [&](const Marker& marker) {
    int file = marker.loc.file == loc.file ? -1 : marker.loc.file;
    markers.insert({{file, marker.loc.line}, marker});
  };
  add({loc, '^', '~', ""});
  for (const auto& label : labels) add({label.loc, '-', '-', label.text});

  int lastLine = 0;
  for (const auto& [place, marker] : markers) lastLine = std::max(lastLine, marker.loc.line);
  size_t width = std::to_string(lastLine).size();
  std::string gutter(width, ' ');
  std::string out = joined(title, "\n");
  Loc previous{.line = 0, .file = -1};
  for (const auto& [place, marker] : markers) {
    const Source& source = sourceOf(marker.loc.file);
    int number = marker.loc.line;
    if (marker.loc.file != previous.file) {
      Loc start = previous.file < 0 ? loc : marker.loc;
      out += joined(gutter, previous.file < 0 ? "-->" : ":::", " ", source.name, ":", start.line,
                    ":", start.column, "\n");
      out += joined(gutter, " |\n");
      previous = {.line = 0, .file = marker.loc.file};
    }
    if (previous.line && number > previous.line + 1) out += "...\n";
    std::string_view line = source.line(number);
    if (number != previous.line) {
      std::string text = std::to_string(number);
      out += joined(std::string(width - text.size(), ' '), text, " | ", line, "\n");
    }
    out += joined(gutter, " | ", underline(line, marker), "\n");
    previous.line = number;
  }
  if (!help.empty()) out += joined(gutter, " = help: ", help, "\n");
  return out;
}

}  // namespace

std::string formatSnippet(std::string_view title, const Source& source, Loc loc) {
  return snippet(title, loc, "", {}, [&](int) -> const Source& { return source; });
}

std::string format(const Diagnostic& d, const Sources& sources) {
  return snippet(joined("error[", codeNumber(d.code), "]: ", d.message), d.loc, d.help,
                 d.labels, [&](int file) -> const Source& { return *sources[file]; });
}

std::string format(const CompileError& error, const Sources& sources) {
  std::string out;
  size_t count = error.diagnostics.size();
  for (size_t i = 0; i < std::min(count, kMostShown); ++i) {
    out += (i ? "\n" : "") + format(error.diagnostics[i], sources);
  }
  if (count > kMostShown) out += joined("\nand ", count - kMostShown, " more errors\n");
  return out;
}

}  // namespace loonie
