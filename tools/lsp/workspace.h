// The files around an open one: which program it belongs to, and what the editor has not
// saved yet.
#pragma once

#include <map>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "source.h"

namespace loonie::lsp {

// The files of the standard library are inside the compiler, and their paths are like
// std/math.loonie, wherever the editor sees them. All others have the full path.
inline bool isStandard(std::string_view path) { return path.starts_with("std/"); }

class Workspace {
 public:
  // The folder that is open in the editor, or "" for none.
  void setRoot(std::string folder);

  std::string pathOf(std::string_view uri) const;
  // "" if there is none. A file of the library is written to disk for this, so that the
  // editor can show it.
  std::string uriOf(const std::string& path) const;

  // What the editor has for this file from now on.
  void write(const std::string& path, std::string text);
  void close(const std::string& path);
  // The texts of the open files, by path.
  const std::map<std::string, std::string>& texts() const { return texts_; }

  // Imports are looked for next to a file and in the folders above, up to the one that its
  // name starts at. That is the open folder, or the one of the file if it is outside.
  Source sourceOf(const std::string& path, std::string text) const;
  Source read(const std::string& path) const;

  // The files that the programs with this one in them start with, the most important first.
  // The methods of a type can come from several files, and only a whole program has all of
  // them. It is this file itself if no other imports it.
  const std::vector<std::string>& startsOf(const std::string& path) const;

 private:
  std::string libraryFolder() const;
  std::vector<std::string> findStarts(const std::string& path) const;
  std::set<std::string> importsOf(const std::string& path) const;

  std::string root_;  // with a / at its end
  std::map<std::string, std::string> texts_;
  mutable std::map<std::string, std::vector<std::string>> starts_;  // what startsOf has found
};

std::string pathOf(const Source& source);

}  // namespace loonie::lsp
