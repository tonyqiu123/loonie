// Source text and places in it.
#pragma once

#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace loonie {

// Where an error points. Lines and columns start at 1. `length` is how many
// characters the marker under the line should cover.
struct Loc {
  int line = 1;
  int column = 1;
  int length = 1;
  int file = 0;  // the number of the file in Sources

  bool operator==(const Loc&) const = default;
};

// For what is not in any source text, such as code that the compiler made up.
inline constexpr Loc kNoLoc = {0, 0, 0};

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
  std::string name;  // for errors
  std::string text;
  int file = 0;
  std::string directory = "";  // where its imports are, with a slash at the end

  std::string_view line(int number) const;
};

// Every file of one program, or every input of one REPL. They are kept, because an
// error can point to any of them at any time.
class Sources {
 public:
  std::shared_ptr<const Source> add(std::string name, std::string text,
                                    std::string directory = "");
  std::shared_ptr<const Source> operator[](int file) const { return all_.at(file); }
  auto begin() const { return all_.begin(); }
  auto end() const { return all_.end(); }

 private:
  std::vector<std::shared_ptr<const Source>> all_;
};

}  // namespace loonie
