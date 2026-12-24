#include "diagnostics.h"

#include <algorithm>
#include <format>
#include <map>
#include <tuple>
#include <utility>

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
  if (!marker.text.empty()) out += std::format(" {}", marker.text);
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
    return std::tie(a.loc.line, a.loc.column) < std::tie(b.loc.line, b.loc.column);
  });
  return std::exchange(all_, {});
}

void Diagnostics::throwIfAny() {
  if (!all_.empty()) throw CompileError(take());
}

CompileError::CompileError(std::vector<Diagnostic> all)
    : std::runtime_error(all.at(0).message), diagnostics(std::move(all)) {}

CompileError::CompileError(Code code, Loc loc, std::string message, std::string help)
    : CompileError(std::vector{Diagnostic{code, loc, std::move(message), std::move(help)}}) {}

std::string formatSnippet(std::string_view title, const Source& source, Loc loc,
                          std::string_view help, const std::vector<Diagnostic::Label>& labels) {
  std::multimap<int, Marker> markers;  // by line
  markers.insert({loc.line, {loc, '^', '~', ""}});
  for (const auto& label : labels) {
    markers.insert({label.loc.line, {label.loc, '-', '-', label.text}});
  }

  size_t width = std::to_string(markers.rbegin()->first).size();
  std::string gutter(width, ' ');
  std::string out = std::format("{}\n", title);
  out += std::format("{}--> {}:{}:{}\n", gutter, source.name, loc.line, loc.column);
  out += std::format("{} |\n", gutter);
  int previous = 0;
  for (const auto& [number, marker] : markers) {
    if (previous && number > previous + 1) out += "...\n";
    std::string_view line = source.line(number);
    if (number != previous) out += std::format("{:>{}} | {}\n", number, width, line);
    out += std::format("{} | {}\n", gutter, underline(line, marker));
    previous = number;
  }
  if (!help.empty()) out += std::format("{} = help: {}\n", gutter, help);
  return out;
}

std::string format(const Diagnostic& d, const Source& source) {
  return formatSnippet(std::format("error[{}]: {}", codeNumber(d.code), d.message), source, d.loc,
                       d.help, d.labels);
}

std::string format(const CompileError& error, const Source& source) {
  std::string out;
  size_t count = error.diagnostics.size();
  for (size_t i = 0; i < std::min(count, kMostShown); ++i) {
    out += (i ? "\n" : "") + format(error.diagnostics[i], source);
  }
  if (count > kMostShown) out += std::format("\nand {} more errors\n", count - kMostShown);
  return out;
}

}  // namespace loonie
