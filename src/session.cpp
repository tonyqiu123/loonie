#include "session.h"

#include "optimizer.h"
#include "prelude.h"
#include "syntax/lexer.h"
#include "syntax/parser.h"

namespace loonie {

Session::Session(Options options, std::ostream& out)
    : options_(options),
      checker_(types_, options.repl),
      compiler_(program_, types_, {.peephole = options.peephole, .repl = options.repl}),
      vm_(program_, out, options.heap) {
  Diagnostics diagnostics;
  const Source& prelude = add("std/prelude.loonie", std::string(kPrelude));
  std::vector<Token> tokens = tokenize(prelude, diagnostics);
  checker_.addPrelude(parse(std::move(tokens), diagnostics), diagnostics);
  diagnostics.throwIfAny();
}

const Source& Session::add(std::string name, std::string text) {
  return *program_.sources.add(std::move(name), std::move(text));
}

Block Session::analyze(const Source& source) {
  Diagnostics diagnostics;
  std::vector<Token> tokens = tokenize(source, diagnostics);
  diagnostics.throwIfAny();
  syntax::Block program = parse(tokens, diagnostics, options_.repl);
  diagnostics.throwIfAny();
  Block tree = checker_.check(std::move(program), diagnostics);
  diagnostics.throwIfAny();

  if (options_.foldConstants) foldConstants(tree, options_.repl);
  if (options_.removeDeadCode) removeDeadCode(tree);
  return tree;
}

const Proto* Session::compile(const Source& source) {
  Checker::Names names = checker_.names();
  try {
    return compiler_.compile(analyze(source));
  } catch (const CompileError&) {
    // A REPL goes on after an error, so it must forget half-declared names.
    checker_.restore(std::move(names));
    throw;
  }
}

void Session::run(const Source& source) { vm_.run(*compile(source)); }

}  // namespace loonie
