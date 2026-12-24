#include "source.h"

#include <algorithm>
#include <format>

namespace loonie {

std::string_view Source::line(int number) const {
  std::string_view rest = text;
  for (int i = 1; i < number; ++i) {
    size_t newline = rest.find('\n');
    if (newline == std::string_view::npos) return "";
    rest.remove_prefix(newline + 1);
  }
  return rest.substr(0, rest.find('\n'));
}

std::string formatError(std::string_view kind, std::string_view message, const Source& source,
                        Loc loc, std::string_view help) {
  std::string_view line = source.line(loc.line);
  size_t before = std::min<size_t>(loc.column - 1, line.size());
  size_t room = std::max<size_t>(line.size() - before, 1);
  size_t length = std::clamp<size_t>(loc.length, 1, room);

  // Copy tabs into the padding so the caret lines up however wide a tab is.
  std::string padding(line.substr(0, before));
  for (char& c : padding) {
    if (c != '\t') c = ' ';
  }

  std::string number = std::to_string(loc.line);
  std::string gutter(number.size(), ' ');
  std::string out = std::format("{}: {}\n", kind, message);
  out += std::format("{}--> {}:{}:{}\n", gutter, source.name, loc.line, loc.column);
  out += std::format("{} |\n", gutter);
  out += std::format("{} | {}\n", number, line);
  out += std::format("{} | {}^{}\n", gutter, padding, std::string(length - 1, '~'));
  if (!help.empty()) out += std::format("{} = help: {}\n", gutter, help);
  return out;
}

}  // namespace loonie
