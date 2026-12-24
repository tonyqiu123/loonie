#include "session.h"

#include "optimizer.h"
#include "standard_library.h"
#include "syntax/lexer.h"
#include "syntax/parser.h"

namespace loonie {

Session::Session(Options options, std::ostream& out)
    : options_(options),
      checker_(types_, options.repl),
      compiler_(program_, types_, {.peephole = options.peephole, .repl = options.repl}),
      modules_(program_.sources, checker_),
      vm_(program_, out, options.heap) {
  Diagnostics diagnostics;
  const Source& prelude = add("std/prelude.loonie", std::string(standardText(kPrelude)));
  std::vector<Token> tokens = tokenize(prelude, diagnostics);
  checker_.addPrelude(parse(std::move(tokens), diagnostics), diagnostics);
  diagnostics.throwIfAny();
}

const Source& Session::add(std::string name, std::string text, std::string directory) {
  return *program_.sources.add(std::move(name), std::move(text), std::move(directory));
}

Block Session::analyze(const Source& source) {
  Diagnostics diagnostics;
  std::vector<Token> tokens = tokenize(source, diagnostics);
  diagnostics.throwIfAny();
  syntax::Block program = options_.repl
                              ? parseReplInput(std::move(tokens), checker_.imported(), diagnostics)
                              : parse(std::move(tokens), diagnostics);
  std::vector<int> imports = modules_.load(program, source, diagnostics);
  diagnostics.throwIfAny();
  if (options_.repl) undo_ = checker_.names();
  Block tree = checker_.check(std::move(program), imports, diagnostics);
  diagnostics.throwIfAny();

  if (options_.foldConstants) foldConstants(tree, options_.repl);
  if (options_.removeDeadCode) removeDeadCode(tree);
  return tree;
}

const Proto* Session::compile(const Source& source) {
  undo_.reset();
  try {
    return compiler_.compile(analyze(source));
  } catch (const CompileError&) {
    // A REPL goes on after an error, so it must forget half-declared names.
    if (undo_) checker_.restore(std::move(*undo_));
    throw;
  }
}

void Session::run(const Source& source) { vm_.run(*compile(source)); }

}  // namespace loonie
