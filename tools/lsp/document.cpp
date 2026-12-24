#include "lsp/document.h"

#include <algorithm>
#include <cctype>
#include <format>

#include "format.h"
#include "lsp/completion.h"
#include "lsp/outline.h"
#include "lsp/rename.h"
#include "lsp/uri.h"
#include "syntax/syntax.h"

namespace loonie::lsp {
namespace {

constexpr int kError = 1;  // a number from the protocol

// Imports are looked for next to the file and in the folders above, up to the one that its
// name starts at. That is the open folder, because nobody knows which file is the main one.
Source sourceOf(const std::string& uri, std::string text, const std::string& root) {
  std::string path = pathOf(uri);
  size_t folder = path.rfind('/') + 1;
  bool isInside = !root.empty() && path.starts_with(root);
  return {path.substr(isInside ? root.size() : folder), std::move(text), 0, path.substr(0, folder)};
}

// The page about this kind of error.
std::string linkFor(Code code) {
  std::string link = "https://tonyqiu123.github.io/loonie/guide/errors.html#";
  for (char c : codeNumber(code)) link += static_cast<char>(std::tolower(c));
  return link;
}

bool isInWord(char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_'; }

// The comment in the lines above a declaration, without its slashes.
std::string commentAbove(const Source& source, int line) {
  std::string comment;
  while (--line >= 1) {
    std::string_view text = source.line(line);
    text.remove_prefix(std::min(text.find_first_not_of(' '), text.size()));
    if (!text.starts_with("//")) break;
    text.remove_prefix(text.starts_with("// ") ? 3 : 2);
    comment.insert(0, std::string(text) + "\n");
  }
  return comment;
}

// What a file says about itself in its first lines. A comment without an empty line behind
// it is about the first declaration.
std::string commentAtTop(const Source& source) {
  int line = 1;
  while (source.line(line).starts_with("//")) ++line;
  return source.line(line).empty() ? commentAbove(source, line) : "";
}

}  // namespace

Document::Document(std::string uri, std::string text, const std::string& root)
    : uri_(std::move(uri)),
      source_(sourceOf(uri_, std::move(text), root)),
      positions_(source_.text),
      analysis_(analyze(source_)) {}

Document::Word Document::wordAt(const Json& position) const {
  const std::string& text = source_.text;
  size_t begin = positions_.offset(position);
  size_t end = begin;
  while (begin > 0 && isInWord(text[begin - 1])) --begin;
  while (end < text.size() && isInWord(text[end])) ++end;
  Loc loc = positions_.loc(begin, end);
  loc.file = analysis_.file;
  return {begin, end, loc};
}

Json Document::location(Loc loc) const {
  if (loc.file == analysis_.file) {
    return Json::Object{{"uri", uri_}, {"range", positions_.range(loc)}};
  }
  const Source& source = *analysis_.sources[loc.file];
  std::string path = source.directory + source.name.substr(source.name.rfind('/') + 1);
  if (!path.starts_with('/')) return {};
  return Json::Object{{"uri", uriOf(path)}, {"range", Positions(source.text).range(loc)}};
}

// --- Errors ---

// An error in another file is shown at the import that leads there.
Loc Document::inThisFile(const Diagnostic& error) const {
  if (error.loc.file == analysis_.file) return error.loc;
  const std::string& name = analysis_.sources[error.loc.file]->name;
  Loc first;
  for (const syntax::StmtPtr& stmt : analysis_.program) {
    const auto* import = std::get_if<syntax::ImportStmt>(&stmt->node);
    if (!import) continue;
    if (name.ends_with(import->path.back() + ".loonie")) return import->name.loc;
    if (first.length == 1) first = import->name.loc;
  }
  return first;
}

Json Document::diagnostics() const {
  Json::Array out;
  for (const Diagnostic& error : analysis_.errors) {
    Json::Array related;
    for (const Diagnostic::Label& label : error.labels) {
      Json place = location(label.loc);
      if (!place.isNull()) {
        related.push_back(Json::Object{{"location", std::move(place)}, {"message", label.text}});
      }
    }
    std::string message = error.message;
    if (error.loc.file != analysis_.file) {
      message = std::format("{}:{}: {}", analysis_.sources[error.loc.file]->name, error.loc.line,
                            message);
    }
    if (!error.help.empty()) message += "\nhelp: " + error.help;
    out.push_back(Json::Object{{"range", positions_.range(inThisFile(error))},
                               {"severity", kError},
                               {"code", codeNumber(error.code)},
                               {"codeDescription", Json::Object{{"href", linkFor(error.code)}}},
                               {"source", "loonie"},
                               {"message", std::move(message)},
                               {"relatedInformation", std::move(related)}});
  }
  return out;
}

// --- The whole file ---

Json Document::symbols() const { return outline(analysis_.program, positions_); }

Json Document::formatted() const {
  // Null tells the editor that there is nothing to do. A program with a syntax error
  // cannot be formatted, and its errors are on the screen already.
  try {
    std::string text = format(source_);
    if (text == source_.text) return {};
    return Json::Array{Json::Object{{"range", positions_.range(0, source_.text.size())},
                                    {"newText", std::move(text)}}};
  } catch (const CompileError&) {
    return {};
  }
}

// --- One name ---

std::string Document::commentOn(const Declared& declared) const {
  switch (declared.kind) {
    case Declared::Kind::Variable:
    case Declared::Kind::TypeParameter:
    case Declared::Kind::Field:
    case Declared::Kind::Variant: return "";  // it may share its line with others
    case Declared::Kind::Module: {
      auto file = analysis_.modules.find(declared.loc);
      return file == analysis_.modules.end() ? "" : commentAtTop(*analysis_.sources[file->second]);
    }
    default: return commentAbove(*analysis_.sources[declared.loc.file], declared.loc.line);
  }
}

Json Document::hover(const Json& position) const {
  Word word = wordAt(position);
  const Declared* declared = analysis_.declarationOf(word.loc);
  if (!declared) return {};
  std::string text = "```loonie\n" + declared->text + "\n```";
  if (std::string comment = commentOn(*declared); !comment.empty()) text += "\n" + comment;
  return Json::Object{
      {"contents", Json::Object{{"kind", "markdown"}, {"value", std::move(text)}}},
      {"range", positions_.range(word.loc)}};
}

Json Document::definition(const Json& position) const {
  const Declared* declared = analysis_.declarationOf(wordAt(position).loc);
  if (!declared) return {};
  // A module leads to its file, or to the import if the file is not on disk.
  if (auto file = analysis_.modules.find(declared->loc); file != analysis_.modules.end()) {
    Json start = location({1, 1, 0, file->second});
    if (!start.isNull()) return start;
  }
  return location(declared->loc);
}

std::vector<Loc> Document::placesOf(const Declared& declared) const {
  std::vector<Loc> places;
  auto add = [&](Place place) {
    if (place.file != analysis_.file) return;
    places.push_back({place.line, place.column, static_cast<int>(declared.name.size()), place.file});
  };
  add(declared.loc);
  for (const auto& [place, declaration] : analysis_.uses.names) {
    if (Place(declaration) == Place(declared.loc)) add(place);
  }
  std::ranges::sort(places, {}, [](Loc loc) { return Place(loc); });
  return places;
}

Json Document::references(const Json& position, bool withDeclaration) const {
  const Declared* declared = analysis_.declarationOf(wordAt(position).loc);
  if (!declared) return {};
  Json::Array out;
  for (Loc place : placesOf(*declared)) {
    if (withDeclaration || Place(place) != Place(declared->loc)) out.push_back(location(place));
  }
  return out;
}

Json Document::renameable(const Json& position) const {
  Word word = wordAt(position);
  const Declared* declared = analysis_.declarationOf(word.loc);
  if (!declared || declared->loc.file != analysis_.file) return {};
  return positions_.range(word.loc);
}

Json Document::rename(const Json& position, const std::string& name) const {
  const Declared* declared = analysis_.declarationOf(wordAt(position).loc);
  if (!declared) throw Refusal("there is no name here that could be changed");
  if (declared->loc.file != analysis_.file) {
    throw Refusal(std::format("'{}' is declared in another file, so rename it there", declared->name));
  }
  if (declared->kind == Declared::Kind::Module && declared->text.find(" as ") == std::string::npos) {
    throw Refusal(std::format("'{}' is the name of a file. To call it something else here, write {} as {};",
                              declared->name, declared->text, name));
  }
  std::vector<Loc> places = placesOf(*declared);
  if (std::string problem = problemWithRename(source_, analysis_, places, name); !problem.empty()) {
    throw Refusal(problem);
  }
  Json::Array edits;
  for (Loc place : places) {
    edits.push_back(Json::Object{{"range", positions_.range(place)}, {"newText", name}});
  }
  return Json::Object{{"changes", Json::Object{{uri_, std::move(edits)}}}};
}

Json Document::completion(const Json& position) const {
  Word word = wordAt(position);
  return completions(source_, word.begin, word.end);
}

}  // namespace loonie::lsp
