// Ties the stages together: source text in, output out.
#pragma once

#include <memory>
#include <optional>
#include <ostream>
#include <string>

#include "check/checker.h"
#include "compile/compiler.h"
#include "modules.h"
#include "vm.h"

namespace loonie {

struct Options {
  bool foldConstants = true;
  bool removeDeadCode = true;
  bool peephole = true;
  bool repl = false;
  Uses* uses = nullptr;  // where to record what the names stand for, if anywhere
  const OpenFiles* openFiles = nullptr;  // see Modules
  bool checkLibrary = false;  // also the functions of std/ that the program does not use
  std::vector<std::string> arguments = {};  // for the program
  Heap::Options heap;
};

// One program, or one whole REPL conversation. Names, functions and globals
// from earlier calls stay available to later ones.
class Session {
 public:
  Session(Options options, std::ostream& out);

  // The result goes into the functions below. It stays valid as long as the session.
  // `directory` is where the imports of the file are looked for, with a slash at the end.
  const Source& add(std::string name, std::string text, std::string directory = "");

  // Lexer, parser, checker and tree optimizations. Throws CompileError.
  Block analyze(const Source& source);
  // Everything up to bytecode. Throws CompileError and then keeps no trace of it.
  const Proto* compile(const Source& source);
  // Compiles and runs. Throws CompileError or RuntimeError.
  void run(const Source& source);

  const Program& program() const { return program_; }
  Heap::Stats heapStats() const { return vm_.heapStats(); }

 private:
  Options options_;
  std::optional<Checker::Names> undo_;  // the names before the program that is compiled
  TypeTable types_;
  Program program_;
  Checker checker_;
  Compiler compiler_;
  Modules modules_;
  VM vm_;
};

}  // namespace loonie
