// A compiled program as text. It can be kept and run later, and another compiler can make it:
// the one in selfhost/ writes the same text as this one.
//
//   loonie bytecode 1
//   sources 1
//   7:a.loonie 9:print(1);
//   ...
//   code 3
//   at 1 7 1 0
//   LOAD_INT 0 1 0
//
// It is a list of words and numbers with a space or a line end behind each. Text has its
// length in front, as in 7:a.loonie. An instruction has its name and three numbers, one for each
// letter in LOONIE_OPCODES and 0 for the rest. The place in the source stands in front of the
// first instruction that has it: line, column, length and file.
#pragma once

#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include "bytecode.h"

namespace loonie {

std::string writeBytecode(const Program& program, const Proto& script);

struct LoadedProgram {
  std::vector<std::unique_ptr<Type>> types;  // the program refers to them
  Program program;
  const Proto* script = nullptr;
};

struct BadBytecode : std::runtime_error {
  using std::runtime_error::runtime_error;
};

// Checks that the text is complete and that every number in it refers to something. It
// believes what the text says about types, so a file that was changed on purpose can crash the
// VM: only run what you would run as a program. Throws BadBytecode.
LoadedProgram readBytecode(std::string_view text);

}  // namespace loonie
