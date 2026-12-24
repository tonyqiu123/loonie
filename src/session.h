// Ties the stages together: source text in, output out.
#pragma once

#include <memory>
#include <ostream>
#include <string>

#include "check/checker.h"
#include "compile/compiler.h"
#include "vm.h"

namespace loonie {

struct Options {
  bool foldConstants = true;
  bool removeDeadCode = true;
  bool peephole = true;
  bool repl = false;
  Heap::Options heap;
};

// One program, or one whole REPL conversation. Names, functions and globals
// from earlier calls stay available to later ones.
class Session {
 public:
  Session(Options options, std::ostream& out);

  // Lexer, parser, checker and tree optimizations. Throws CompileError.
  Block analyze(const Source& source);
  // Everything up to bytecode. Throws CompileError and then keeps no trace of it.
  const Proto* compile(std::shared_ptr<const Source> source);
  // Compiles and runs. Throws CompileError or RuntimeError.
  void run(std::shared_ptr<const Source> source);

  const Program& program() const { return program_; }
  const Heap::Stats& heapStats() const { return vm_.heapStats(); }

 private:
  Options options_;
  TypeTable types_;
  Program program_;
  Checker checker_;
  Compiler compiler_;
  VM vm_;
};

}  // namespace loonie
