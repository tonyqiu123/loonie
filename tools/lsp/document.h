// One open file: its text, and what the compiler knows about it.
#pragma once

#include <string>
#include <vector>

#include "diagnostics.h"
#include "json.h"
#include "lsp/positions.h"
#include "source.h"
#include "syntax/syntax.h"

namespace loonie::lsp {

class Document {
 public:
  Document(std::string uri, std::string text);
  Document(const Document&) = delete;
  Document& operator=(const Document&) = delete;

  // Each of these is the answer to a request, in the words of the protocol.
  Json diagnostics() const;
  Json symbols() const;
  Json formatted() const;

 private:
  Json location(Loc loc) const;

  std::string uri_;
  Source source_;
  Positions positions_;
  syntax::Block program_;  // without the statements that have syntax errors
  std::vector<Diagnostic> errors_;
};

}  // namespace loonie::lsp
