#include "session.h"

#include "lexer.h"
#include "optimizer.h"
#include "parser.h"

namespace loonie {

Session::Session(Options options, std::ostream& out)
    : options_(options),
      checker_(types_, options.repl),
      compiler_(program_, types_, {.peephole = options.peephole, .repl = options.repl}),
      vm_(program_, out, options.gcStress) {}

Block Session::analyze(const Source& source) {
  Block ast = parse(tokenize(source), options_.repl);
  checker_.check(ast);
  if (options_.foldConstants) foldConstants(ast, options_.repl);
  if (options_.removeDeadCode) removeDeadCode(ast);
  return ast;
}

const Proto* Session::compile(std::shared_ptr<const Source> source) {
  Checker::Names names = checker_.names();
  try {
    Block ast = analyze(*source);
    return compiler_.compile(ast, std::move(source));
  } catch (const CompileError&) {
    // A REPL goes on after an error, so it must forget half-declared names.
    checker_.restore(std::move(names));
    throw;
  }
}

void Session::run(std::shared_ptr<const Source> source) { vm_.run(*compile(std::move(source))); }

}  // namespace loonie
