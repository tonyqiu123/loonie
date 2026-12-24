#include "source.h"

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

}  // namespace loonie
