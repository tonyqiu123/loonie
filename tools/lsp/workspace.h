// The files around an open one: which program it belongs to, and what the editor has not
// saved yet.
#pragma once

#include <map>
#include <set>
#include <string>
#include <vector>

#include "source.h"

namespace loonie::lsp {

class Workspace {
 public:
  // The folder that is open in the editor, or "" for none.
  void setRoot(std::string folder);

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
  std::vector<std::string> findStarts(const std::string& path) const;
  std::set<std::string> importsOf(const std::string& path) const;

  std::string root_;  // with a / at its end
  std::map<std::string, std::string> texts_;
  mutable std::map<std::string, std::vector<std::string>> starts_;  // what startsOf has found
};

// Where the file is, or "" for those of the standard library, which are not on disk.
std::string pathOf(const Source& source);

}  // namespace loonie::lsp
