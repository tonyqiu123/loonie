// Layout documents: text that knows where it may break. This is the algorithm of
// Philip Wadler's "A prettier printer" in its usual imperative form.
//
// A group is printed on one line if it fits. If not, all its own line breaks become
// real ones, and the groups inside it get the same choice again. A group that holds
// a finished block of several lines counts as fitting when its first line does. So
// `f(a, fn() {` can stay together although the block below it is long.
#pragma once

#include <string>
#include <variant>
#include <vector>

namespace loonie {

struct Doc {
  struct Line {
    bool space;          // what is there instead when the group stays on one line
    bool hard;           // always breaks, and with it the group it is in
    bool blank = false;  // leaves an empty line
  };
  struct Group {
    std::vector<Doc> parts;
    bool broken;  // has a hard line that is not inside a smaller group
  };
  struct Indent { std::vector<Doc> parts; };  // only counts while the group is broken
  struct IfBroken { std::string text; };
  // Moves to the end of its line. Comments on lines below each other are aligned.
  struct LineComment { std::string text; };

  std::variant<std::string, Line, Group, Indent, IfBroken, LineComment> node;
};

using Docs = std::vector<Doc>;

Doc group(Docs parts);
Doc indent(Docs parts);

// Lines end without spaces, and the text ends with one line break.
std::string layout(const Docs& docs, int width);

}  // namespace loonie
