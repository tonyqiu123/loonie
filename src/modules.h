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
#include "syntax/syntax.h"

namespace loonie {

class Modules {
 public:
  Modules(Sources& sources, Checker& checker) : sources_(sources), checker_(checker) {}

  // The number that the checker has for each import of the program, in their order. The
  // numbers can be used only if nothing was reported.
  std::vector<int> load(const syntax::Block& program, const Source& from,
                        Diagnostics& diagnostics);

 private:
  struct File {
    std::string name;       // for errors: shapes/circle.loonie
    std::string directory;  // see Source
    std::string text;
  };
  std::vector<int> loadAll(const syntax::Block& program, const Source& from,
                           Diagnostics& diagnostics);
  std::optional<File> find(const syntax::ImportStmt& import, const Source& from) const;
  int load(const syntax::ImportStmt& import, const Source& from, Diagnostics& diagnostics);
  void reportMissing(const syntax::ImportStmt& import, Diagnostics& diagnostics) const;

  // Instead of a number.
  static constexpr int kLoading = -1;
  static constexpr int kFailed = -2;

  Sources& sources_;
  Checker& checker_;
  std::map<std::string, int> loaded_;  // by path
};

}  // namespace loonie
