#include "session.h"

#include "optimizer.h"
#include "syntax/lexer.h"
#include "syntax/parser.h"

namespace loonie {

Session::Session(Options options, std::ostream& out)
    : options_(options),
      checker_(types_, options.repl),
      compiler_(program_, types_, {.peephole = options.peephole, .repl = options.repl}),
      vm_(program_, out, options.heap) {}

Block Session::analyze(const Source& source) {
  Diagnostics diagnostics;
  std::vector<Token> tokens = tokenize(source, diagnostics);
  diagnostics.throwIfAny();
  syntax::Block program = parse(tokens, diagnostics, options_.repl);
  diagnostics.throwIfAny();
  Block tree = checker_.check(program, diagnostics);
  diagnostics.throwIfAny();

  if (options_.foldConstants) foldConstants(tree, options_.repl);
  if (options_.removeDeadCode) removeDeadCode(tree);
  return tree;
}

const Proto* Session::compile(std::shared_ptr<const Source> source) {
  Checker::Names names = checker_.names();
  try {
    Block tree = analyze(*source);
    return compiler_.compile(tree, std::move(source));
  } catch (const CompileError&) {
    // A REPL goes on after an error, so it must forget half-declared names.
    checker_.restore(std::move(names));
    throw;
  }
}

void Session::run(std::shared_ptr<const Source> source) { vm_.run(*compile(std::move(source))); }

}  // namespace loonie
