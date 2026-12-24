// The text of the files in std/, which the build puts into the program.
#pragma once

#include <span>
#include <string_view>

namespace loonie {

struct StandardFile {
  std::string_view name;  // "math" for std/math.loonie
  std::string_view text;
};

// The one that every program starts with. Nobody can import it.
constexpr std::string_view kPrelude = "prelude";

std::span<const StandardFile> standardFiles();
// The text of a file that has to be there.
std::string_view standardText(std::string_view name);

}  // namespace loonie
