// Everything the compiler can say about one version of a file.
#pragma once

#include <map>
#include <memory>
#include <string>
#include <vector>

#include "check/uses.h"
#include "diagnostics.h"
#include "source.h"
#include "syntax/syntax.h"

namespace loonie::lsp {

struct Analysis {
  syntax::Block program;  // without the statements that have syntax errors
  std::vector<Diagnostic> errors;
  Uses uses;
  Sources sources;  // this file, the ones that it imports, and the prelude
  int file = 0;     // the number of this one
  // From the name of a module, where it is imported, to the number of its file.
  std::map<Place, int> modules;

  // Where the name at this place is declared, which can be the place itself. Null if
  // there is no name, or if it means nothing.
  const Declared* declarationOf(Place place) const;
};

Analysis analyze(const Source& source);

}  // namespace loonie::lsp
