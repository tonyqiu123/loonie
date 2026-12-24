#include "lsp/document.h"

#include <algorithm>
#include <cctype>
#include <format>

#include "format.h"
#include "lsp/builtin_help.h"
#include "lsp/completion.h"
#include "lsp/outline.h"
#include "lsp/rename.h"
#include "syntax/syntax.h"

namespace loonie::lsp {
namespace {

constexpr int kError = 1;  // a number from the protocol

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

Document::Document(std::string uri, const Workspace& workspace)
    : uri_(std::move(uri)),
      path_(workspace.pathOf(uri_)),
      workspace_(workspace),
      source_(workspace.read(path_)),
      positions_(source_.text),
      analysis_(analyze(path_, workspace)) {}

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

std::string Document::uriFor(const std::string& path) const {
  return path == path_ ? uri_ : workspace_.uriOf(path);
}

Json Document::location(Loc loc) const {
  const Source& source = *analysis_.sources[loc.file];
  std::string uri = uriFor(pathOf(source));
  if (uri.empty()) return {};
  return Json::Object{{"uri", uri}, {"range", Positions(source.text).range(loc)}};
}

std::map<std::string, std::vector<Json>> Document::rangesOf(const Places& places,
                                                            size_t length) const {
  std::map<std::string, std::vector<Json>> result;
  for (const auto& [path, inFile] : places) {
    const std::string text = workspace_.read(path).text;
    Positions positions(text);
    for (const Place& place : inFile) {
      size_t begin = positions.offset(place.line, place.column);
      result[path].push_back(positions.range(begin, begin + length));
    }
  }
  return result;
}

// --- Errors ---

// An error in another file is shown at the import that leads there. If the program starts
// somewhere else, the ones of files that this one does not import are not its business.
std::optional<Loc> Document::inThisFile(const Diagnostic& error) const {
  if (error.loc.file == analysis_.file) return error.loc;
  std::optional<Loc> first;
  for (const syntax::StmtPtr& stmt : analysis_.program) {
    const auto* import = std::get_if<syntax::ImportStmt>(&stmt->node);
    if (!import) continue;
    const Loc& loc = import->name.loc;
    auto file = analysis_.modules.find(loc);
    if (file != analysis_.modules.end() && file->second == error.loc.file) return loc;
    if (!first) first = loc;
  }
  return analysis_.isStart ? first : std::nullopt;
}

Json Document::diagnostics() const {
  Json::Array out;
  for (const Diagnostic& error : analysis_.errors) {
    std::optional<Loc> place = inThisFile(error);
    if (!place) continue;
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
    out.push_back(Json::Object{{"range", positions_.range(*place)},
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

const BuiltinHelp* Document::builtinAt(const Word& word) const {
  const std::string& text = source_.text;
  bool isMember = word.begin > 0 && text[word.begin - 1] == '.';
  bool isCall = word.end < text.size() && text[word.end] == '(';
  if (isMember || !isCall) return nullptr;
  return helpFor(std::string_view(text).substr(word.begin, word.end - word.begin));
}

Json Document::hover(const Json& position) const {
  Word word = wordAt(position);
  std::string text;
  std::string comment;
  if (const Declared* declared = analysis_.declarationOf(word.loc)) {
    text = declared->text;
    comment = commentOn(*declared);
  } else if (auto file = analysis_.modules.find(word.loc); file != analysis_.modules.end()) {
    const Source& source = *analysis_.sources[file->second];
    text = "// " + source.name;
    comment = commentAtTop(source);
  } else if (const BuiltinHelp* help = builtinAt(word)) {
    text = help->signature;
    comment = help->comment;
  } else {
    return {};
  }
  text = "```loonie\n" + text + "\n```";
  if (!comment.empty()) text += "\n" + comment;
  return Json::Object{
      {"contents", Json::Object{{"kind", "markdown"}, {"value", std::move(text)}}},
      {"range", positions_.range(word.loc)}};
}

Json Document::definition(const Json& position) const {
  Loc loc = wordAt(position).loc;
  const Declared* declared = analysis_.declarationOf(loc);
  if (declared) loc = declared->loc;
  // A module leads to its file, or to the import if the file is not on disk.
  if (auto file = analysis_.modules.find(loc); file != analysis_.modules.end()) {
    Json start = location({1, 1, 0, file->second});
    if (!start.isNull()) return start;
  }
  return declared ? location(loc) : Json();
}

Json Document::references(const Json& position, bool withDeclaration) const {
  const Declared* declared = analysis_.declarationOf(wordAt(position).loc);
  if (!declared) return {};
  Places places;
  std::string home = pathOf(*analysis_.sources[declared->loc.file]);
  if (isStandard(home)) {
    addPlaces(places, analysis_, declared->loc);
  } else {
    places = Renaming(workspace_, home, *declared).places();
  }
  Place declaration = declared->loc;
  declaration.file = 0;
  if (!withDeclaration) places[home].erase(declaration);
  Json::Array out;
  for (const auto& [path, ranges] : rangesOf(places, declared->name.size())) {
    for (const Json& range : ranges) {
      out.push_back(Json::Object{{"uri", uriFor(path)}, {"range", range}});
    }
  }
  return out;
}

Json Document::renameable(const Json& position) const {
  Word word = wordAt(position);
  const Declared* declared = analysis_.declarationOf(word.loc);
  if (!declared || isStandard(pathOf(*analysis_.sources[declared->loc.file]))) return {};
  return positions_.range(word.loc);
}

Json Document::rename(const Json& position, const std::string& name) const {
  const Declared* declared = analysis_.declarationOf(wordAt(position).loc);
  if (!declared) throw Refusal("there is no name here that could be changed");
  std::string home = pathOf(*analysis_.sources[declared->loc.file]);
  if (isStandard(home)) {
    throw Refusal(std::format("'{}' belongs to the standard library", declared->name));
  }
  bool isFile = declared->kind == Declared::Kind::Module;
  if (isFile && declared->text.find(" as ") == std::string::npos) {
    throw Refusal(std::format(
        "'{}' is the name of a file. To call it something else here, write {} as {};",
        declared->name, declared->text, name));
  }
  Renaming renaming(workspace_, home, *declared);
  if (std::string problem = renaming.problemWith(name); !problem.empty()) throw Refusal(problem);
  Json::Object changes;
  for (const auto& [path, ranges] : rangesOf(renaming.places(), declared->name.size())) {
    Json::Array edits;
    for (const Json& range : ranges) {
      edits.push_back(Json::Object{{"range", range}, {"newText", name}});
    }
    changes.push_back({uriFor(path), std::move(edits)});
  }
  return Json::Object{{"changes", std::move(changes)}};
}

Json Document::completion(const Json& position) const {
  Word word = wordAt(position);
  return completions(path_, workspace_, word.begin, word.end);
}

}  // namespace loonie::lsp
