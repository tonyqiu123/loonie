// The files that a program imports: finds them, and gives them to the checker, each one
// after the files that it imports itself.
#pragma once

#include <map>
#include <optional>
#include <string>
#include <vector>

#include "check/checker.h"
#include "diagnostics.h"
#include "source.h"
#include "standard_library.h"
#include "syntax/syntax.h"

namespace loonie {

// Texts that are newer than the files at their paths, because an editor has not saved them.
// Those of the library have paths like std/math.loonie.
using OpenFiles = std::map<std::string, std::string>;

class Modules {
 public:
  Modules(Sources& sources, Checker& checker, const OpenFiles* openFiles)
      : sources_(sources), checker_(checker), openFiles_(openFiles) {}

  // The number that the checker has for each import of the program, in their order. The
  // numbers can be used only if nothing was reported.
  std::vector<int> load(const syntax::Block& program, const Source& from,
                        Diagnostics& diagnostics);
  std::string textOf(const StandardFile& file) const;

 private:
  struct File {
    std::string name;       // for errors: shapes/circle.loonie
    std::string directory;  // see Source
    std::string text;
  };
  std::vector<int> loadAll(const syntax::Block& program, const Source& from,
                           Diagnostics& diagnostics);
  std::optional<File> find(const syntax::ImportStmt& import, const Source& from) const;
  std::optional<std::string> read(const std::string& path) const;
  int load(const syntax::ImportStmt& import, const Source& from, Diagnostics& diagnostics);
  void reportMissing(const syntax::ImportStmt& import, Diagnostics& diagnostics) const;

  // Instead of a number.
  static constexpr int kLoading = -1;
  static constexpr int kFailed = -2;

  Sources& sources_;
  Checker& checker_;
  const OpenFiles* openFiles_;  // null if there is no editor
  std::map<std::string, int> loaded_;  // by path
};

}  // namespace loonie
