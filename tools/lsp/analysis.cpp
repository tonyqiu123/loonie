#include "lsp/analysis.h"

#include <algorithm>
#include <iostream>
#include <optional>

#include "session.h"
#include "syntax/lexer.h"
#include "syntax/parser.h"

namespace loonie::lsp {
namespace {

// The number of the file that is imported as `path`, or -1 if there is none. It is in the
// folder of `source` or in one above, as Modules::find has it.
int fileOf(const std::string& path, const Source& source, const Sources& sources) {
  auto numberOf = [&](const std::string& name) {
    auto found = std::ranges::find_if(sources, [&](const auto& file) { return file->name == name; });
    return found == sources.end() ? -1 : (*found)->file;
  };
  std::string folder = source.name;
  while (!folder.empty()) {
    folder.pop_back();
    folder.resize(folder.rfind('/') + 1);  // the next one above, or ""
    if (int file = numberOf(folder + path + ".loonie"); file >= 0) return file;
  }
  return -1;
}

// Records what the names of imported files stand for. The checker does not know them, because
// the parser has put them together with the name behind the dot.
void addModules(Analysis& analysis, const std::vector<Token>& tokens, const Source& source) {
  std::map<std::string_view, Loc> modules;
  for (const syntax::StmtPtr& stmt : analysis.program) {
    const auto* import = std::get_if<syntax::ImportStmt>(&stmt->node);
    if (!import || !import->bringsModule()) continue;
    std::string text = "import ";
    std::string path;
    for (const std::string& part : import->path) {
      text += (path.empty() ? "" : ".") + part;
      path += (path.empty() ? "" : "/") + part;
    }
    const std::string& name = import->name.text;
    if (import->hasAlias) text += " as " + name;
    Loc loc = import->name.loc;
    loc.file = analysis.file;
    modules[name] = loc;
    analysis.uses.declarations.insert_or_assign(loc, Declared{Declared::Kind::Module, name, text, loc});
    if (int file = fileOf(path, source, analysis.sources); file >= 0) analysis.modules[loc] = file;
  }
  bool isImport = false;
  for (size_t i = 0; i + 1 < tokens.size(); ++i) {
    if (tokens[i].kind == Tok::Import) isImport = true;
    if (tokens[i].kind == Tok::Semicolon) isImport = false;
    bool isFirst = i == 0 || tokens[i - 1].kind != Tok::Dot;
    if (isImport || !isFirst || tokens[i + 1].kind != Tok::Dot) continue;
    auto module = modules.find(tokens[i].text);
    if (tokens[i].kind != Tok::Identifier || module == modules.end()) continue;
    Loc loc = tokens[i].loc;
    loc.file = analysis.file;
    analysis.uses.names.insert_or_assign(loc, module->second);
  }
}

}  // namespace

const Declared* Analysis::declarationOf(Place place) const {
  auto name = uses.names.find(place);
  auto declaration = uses.declarations.find(name == uses.names.end() ? place : Place(name->second));
  return declaration == uses.declarations.end() ? nullptr : &declaration->second;
}

namespace {

// Checks the program that starts with `start`. Nothing if this says little about the file,
// because it is not reached or cannot be read.
std::optional<Analysis> analyzeFrom(const Source& start, const Source& source,
                                    const Workspace& workspace) {
  Analysis result;
  result.isStart = pathOf(start) == pathOf(source);
  Diagnostics diagnostics;
  std::vector<Token> tokens = tokenize(source, diagnostics);
  result.program = parse(tokens, diagnostics);
  if (!result.isStart && !diagnostics.empty()) return std::nullopt;

  OpenFiles texts = workspace.texts();
  if (!result.isStart) texts[pathOf(source)] = source.text;
  Options options;
  options.uses = &result.uses;
  options.openFiles = &texts;
  Session session(options, std::cerr);
  const Source& added = session.add(start.name, start.text, start.directory);
  result.file = added.file;
  try {
    session.analyze(added);
  } catch (const CompileError& error) {
    result.errors = error.diagnostics;
  }
  result.sources = session.program().sources;
  if (!result.isStart) {
    auto isThis = [&](const auto& file) { return pathOf(*file) == pathOf(source); };
    auto found = std::ranges::find_if(result.sources, isThis);
    if (found == result.sources.end()) return std::nullopt;
    result.file = (*found)->file;
    auto isHere = [&](const auto& entry) { return entry.first.file == result.file; };
    if (std::ranges::none_of(result.uses.declarations, isHere)) return std::nullopt;
  }
  addModules(result, tokens, *result.sources[result.file]);
  return result;
}

}  // namespace

Analysis analyze(const Source& source, const Workspace& workspace) {
  std::string path = pathOf(source);
  if (!path.empty() && workspace.mainOf(path) != path) {
    Source start = workspace.read(workspace.mainOf(path));
    if (std::optional<Analysis> whole = analyzeFrom(start, source, workspace)) return *std::move(whole);
  }
  return *analyzeFrom(source, source, workspace);
}

}  // namespace loonie::lsp
