// One open file: its text, and the answers to what an editor asks about it.
#pragma once

#include <optional>
#include <stdexcept>
#include <string>

#include "json.h"
#include "lsp/analysis.h"
#include "lsp/positions.h"
#include "lsp/rename.h"
#include "lsp/workspace.h"
#include "source.h"

namespace loonie::lsp {

// Why something that the user asked for cannot be done.
class Refusal : public std::runtime_error {
 public:
  using std::runtime_error::runtime_error;
};

struct BuiltinHelp;

class Document {
 public:
  // The text is the one in the workspace.
  Document(std::string uri, const Workspace& workspace);
  Document(const Document&) = delete;
  Document& operator=(const Document&) = delete;

  // Each of these is the answer to a request, in the words of the protocol, or null.
  Json diagnostics() const;
  Json symbols() const;
  Json formatted() const;
  Json hover(const Json& position) const;
  Json definition(const Json& position) const;
  Json references(const Json& position, bool withDeclaration) const;
  // Throws a Refusal if the program would not mean the same any more.
  Json rename(const Json& position, const std::string& name) const;
  // The range that a rename would start with, or null if there is nothing to rename.
  Json renameable(const Json& position) const;
  Json completion(const Json& position) const;

 private:
  struct Word {
    size_t begin, end;  // in the text
    Loc loc;
  };
  // The word that the cursor is in, or right behind.
  Word wordAt(const Json& position) const;
  // The same as `uri_` for this file, however the editor has written it.
  std::string uriFor(const std::string& path) const;
  // Null for the files of the standard library, which are not on disk.
  Json location(Loc loc) const;
  // If it is a call of a builtin function that the program has not declared itself.
  const BuiltinHelp* builtinAt(const Word& word) const;
  // For names of this length, in the words of the protocol.
  std::map<std::string, std::vector<Json>> rangesOf(const Places& places, size_t length) const;
  // What the program says about it in a comment, or "".
  std::string commentOn(const Declared& declared) const;
  // Where to show an error, if this file has to do with it.
  std::optional<Loc> inThisFile(const Diagnostic& error) const;

  std::string uri_;
  std::string path_;
  const Workspace& workspace_;
  Source source_;
  Positions positions_;
  Analysis analysis_;
};

}  // namespace loonie::lsp
