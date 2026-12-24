#include "lsp/analysis.h"

#include <iostream>

#include "session.h"
#include "syntax/lexer.h"
#include "syntax/parser.h"

namespace loonie::lsp {

const Declared* Analysis::declarationOf(Place place) const {
  auto name = uses.names.find(place);
  auto declaration = uses.declarations.find(name == uses.names.end() ? place : Place(name->second));
  return declaration == uses.declarations.end() ? nullptr : &declaration->second;
}

Analysis analyze(const Source& source) {
  Analysis result;
  Diagnostics diagnostics;
  result.program = parse(tokenize(source, diagnostics), diagnostics);

  Options options;
  options.uses = &result.uses;
  Session session(options, std::cerr);
  const Source& added = session.add(source.name, source.text, source.directory);
  result.file = added.file;
  try {
    session.analyze(added);
  } catch (const CompileError& error) {
    result.errors = error.diagnostics;
  }
  result.sources = session.program().sources;
  return result;
}

}  // namespace loonie::lsp
