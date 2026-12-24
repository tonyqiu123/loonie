// One open file: its text, and the answers to what an editor asks about it.
#pragma once

#include <stdexcept>
#include <string>

#include "json.h"
#include "lsp/analysis.h"
#include "lsp/positions.h"
#include "source.h"

namespace loonie::lsp {

// Why something that the user asked for cannot be done.
class Refusal : public std::runtime_error {
 public:
  using std::runtime_error::runtime_error;
};

class Document {
 public:
  // `root` is the folder that is open in the editor, with a / at its end, or "".
  Document(std::string uri, std::string text, const std::string& root);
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
  // Null for a file that is not on disk, such as those of the standard library.
  Json location(Loc loc) const;
  // What the program says about it in a comment, or "".
  std::string commentOn(const Declared& declared) const;
  // Every place in this file with a name for this declaration, in order.
  std::vector<Loc> placesOf(const Declared& declared) const;
  Loc inThisFile(const Diagnostic& error) const;

  std::string uri_;
  Source source_;
  Positions positions_;
  Analysis analysis_;
};

}  // namespace loonie::lsp
