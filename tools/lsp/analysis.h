// Everything the compiler can say about one version of a file.
#pragma once

#include <map>
#include <memory>
#include <string>
#include <vector>

#include "check/uses.h"
#include "diagnostics.h"
#include "source.h"
#include "lsp/workspace.h"
#include "syntax/syntax.h"

namespace loonie::lsp {

struct Analysis {
  syntax::Block program;  // without the statements that have syntax errors
  std::vector<Diagnostic> errors;
  Uses uses;
  Sources sources;  // this file, others of the program, and the library
  int file = 0;     // the number of this one
  bool isStart = true;  // whether the program starts with this file
  // From the name of a module, where it is imported, to the number of its file.
  std::map<Place, int> modules;

  // Where the name at this place is declared, which can be the place itself. Null if
  // there is no name, or if it means nothing.
  const Declared* declarationOf(Place place) const;
};

// `source` can differ from what the workspace has for this file, to try something out.
Analysis analyze(const Source& source, const Workspace& workspace);

}  // namespace loonie::lsp
