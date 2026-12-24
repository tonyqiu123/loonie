// What the names in a program stand for. Editors ask for this. A normal compile does not
// record it.
#pragma once

#include <compare>
#include <map>
#include <string>

#include "source.h"

namespace loonie {

// A Loc without its length, as the key of a map.
struct Place {
  int file, line, column;
  Place(Loc loc) : file(loc.file), line(loc.line), column(loc.column) {}
  auto operator<=>(const Place&) const = default;
};

struct Declared {
  enum class Kind { Variable, Constant, Function, Method, Struct, Enum, Variant, Field, Interface,
                    TypeParameter, Module };
  Kind kind;
  std::string name;
  std::string text;  // in the words of the language, as in fn area(self) -> float
  Loc loc;           // of the name
};

// Names, and where they are declared. A builtin is declared nowhere, which is line 0.
using Candidates = std::map<std::string, Loc>;

struct Uses {
  std::map<Place, Declared> declarations;  // of all files, by the place of their name
  std::map<Place, Loc> names;              // from a name to its declaration
  std::map<Place, Candidates> missing;     // for a name that means nothing: what would
};

}  // namespace loonie
