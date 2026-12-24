// Source text and places in it.
#pragma once

#include <string>
#include <string_view>

namespace loonie {

// Where an error points. Lines and columns start at 1. `length` is how many
// characters the marker under the line should cover.
struct Loc {
  int line = 1;
  int column = 1;
  int length = 1;
};

struct Position {
  int line = 1;
  int column = 1;
};

// All the text of an expression or a statement. `end` is the position right after
// its last character.
struct Range {
  Position begin;
  Position end;
};

struct Source {
  std::string name;
  std::string text;

  std::string_view line(int number) const;
};

}  // namespace loonie
