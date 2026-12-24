// The text of the files in std/, which the build puts into the program.
#pragma once

#include <span>
#include <string>
#include <string_view>

namespace loonie {

struct StandardFile {
  std::string_view name;  // "math" for std/math.loonie, "prelude/maps" for std/prelude/maps.loonie
  std::string_view text;
};

// What every program starts with. A file can use the ones in front of it.
constexpr std::string_view kPrelude[] = {"prelude/core",    "prelude/numbers", "prelude/options",
                                         "prelude/arrays",  "prelude/strings", "prelude/tuples",
                                         "prelude/maps"};
inline bool isPrelude(const StandardFile& file) { return file.name.starts_with("prelude/"); }

// The name that errors have for it, as in std/math.loonie.
inline std::string pathOf(const StandardFile& file) {
  return "std/" + std::string(file.name) + ".loonie";
}

std::span<const StandardFile> standardFiles();
// The text of a file that has to be there.
std::string_view standardText(std::string_view name);

}  // namespace loonie
