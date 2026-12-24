// Finds a name in all programs that have it, and changes it if they stay the same.
#pragma once

#include <map>
#include <set>
#include <string>
#include <vector>

#include "lsp/analysis.h"

namespace loonie::lsp {

// By path, without the numbers of files, which are others in every program.
using Places = std::map<std::string, std::set<Place>>;

// Adds the declaration and everything in this program that means it.
void addPlaces(Places& places, const Analysis& program, Place declaration);

class Renaming {
 public:
  // For what this file declares.
  Renaming(const Workspace& workspace, const std::string& path, const Declared& declared);

  const Places& places() const { return places_; }
  // Tries it out: writes `name` at all places, and compares what every name stands for before
  // and after. Returns what is wrong, or "".
  std::string problemWith(const std::string& name) const;

 private:
  const Workspace& workspace_;
  std::string path_;
  std::vector<std::string> starts_;
  std::vector<Analysis> programs_;  // one for each of the starts
  Places places_;
  size_t length_;  // of the name
};

}  // namespace loonie::lsp
