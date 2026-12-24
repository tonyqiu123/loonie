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

std::shared_ptr<const Source> Sources::add(std::string name, std::string text,
                                           std::string directory) {
  int file = static_cast<int>(all_.size());
  Source source{std::move(name), std::move(text), file, std::move(directory)};
  return all_.emplace_back(std::make_shared<const Source>(std::move(source)));
}

}  // namespace loonie
