// Turns machine-level IR with real registers into assembly text.
#pragma once

#include <string>
#include <vector>

#include "ir/ir.h"
#include "native/mir.h"

namespace loonie::native {

// The assembly of one function, with the source position each line came from.
std::vector<ir::Line> emitArm64(const MFunction& function, const Target& target);
std::vector<ir::Line> emitX64(const MFunction& function, const Target& target);

struct Listing {
  struct Part {
    std::string name;
    std::vector<ir::Line> lines;
    // Where the first of ir::Function::locals is, counted from the frame pointer. The others
    // follow. Only if they are still there after the passes.
    int64_t variables = 0;
  };
  std::vector<Part> functions;
  std::string data;  // constants and the tables for the runtime

  std::string text() const;
};

// Everything after the optimizer: selection, register allocation and emission.
Listing generate(const ir::Module& module, const Target& target);

// A string literal in assembler syntax.
std::string quoted(std::string_view text);

// The label behind call or check number `position` of a function.
std::string siteLabel(const MFunction& function, int position, const Target& target);

}  // namespace loonie::native
