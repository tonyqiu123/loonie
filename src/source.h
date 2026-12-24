// Source text, positions in it, and the errors that point at them.
#pragma once

#include <stdexcept>
#include <string>
#include <string_view>

namespace loonie {

// A place in the source. Lines and columns start at 1. `length` is how many
// characters the marker under the line should cover.
struct Loc {
  int line = 1;
  int column = 1;
  int length = 1;
};

struct Source {
  std::string name;
  std::string text;

  std::string_view line(int number) const;
};

// Thrown by the lexer, parser, checker and compiler. The first error stops the
// compilation.
class CompileError : public std::runtime_error {
 public:
  CompileError(Loc loc, const std::string& message, std::string help = "")
      : std::runtime_error(message), loc(loc), help(std::move(help)) {}

  Loc loc;
  std::string help;
};

// Renders "error: message", the position, the source line and a caret under it.
std::string formatError(std::string_view kind, std::string_view message, const Source& source,
                        Loc loc, std::string_view help = "");

}  // namespace loonie
