// Everything the compiler can say about one version of a file, and the program around it.
#pragma once

#include <map>
#include <memory>
#include <string>
#include <vector>

#include "check/uses.h"
#include "diagnostics.h"
#include "lsp/workspace.h"
#include "source.h"
#include "syntax/syntax.h"

namespace loonie::lsp {

struct Analysis {
  syntax::Block program;  // without the statements that have syntax errors
  std::vector<Diagnostic> errors;
  Uses uses;
  Sources sources;  // this file, others of the program, and the library
  int file = 0;     // the number of this one, or kNoFile
  bool isStart = true;  // whether the program starts with this file
  // From the name of a module, where it is imported, to the number of its file.
  std::map<Place, int> modules;

  // Where the name at this place is declared, which can be the place itself. Null if
  // there is no name, or if it means nothing.
  const Declared* declarationOf(Place place) const;

  // The program does not reach the file, or one of them has syntax errors.
  static constexpr int kNoFile = -1;
};

// The file as a part of the first program that it belongs to, or on its own if this program
// says nothing about it.
Analysis analyze(const std::string& path, const Workspace& workspace);
// The file as a part of the program that starts with `start`.
Analysis analyzeFrom(const std::string& start, const std::string& path,
                     const Workspace& workspace);

}  // namespace loonie::lsp
