// Puts text and whole numbers together.
#pragma once

#include <concepts>
#include <string>
#include <type_traits>

namespace loonie {

// std::format can do much more, and for that it needs the locales of the C++ library. In code
// that is part of every compiled program, they would make up most of the file.
template <typename... Parts>
std::string joined(const Parts&... parts) {
  std::string out;
  auto add = [&]<typename Part>(const Part& part) {
    if constexpr (std::integral<Part> && !std::same_as<Part, char>) {
      out += std::to_string(part);
    } else {
      out += part;
    }
  };
  (add(parts), ...);
  return out;
}

}  // namespace loonie
