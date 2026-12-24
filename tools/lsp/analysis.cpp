#include "lsp/analysis.h"

#include <algorithm>
#include <format>
#include <iostream>
#include <set>

#include "session.h"
#include "standard_library.h"
#include "syntax/lexer.h"
#include "syntax/parser.h"

namespace loonie::lsp {
namespace {

// The number of the file that is imported as `path`, or -1 if there is none. It is in the
// folder of `source` or in one above, as Modules::find has it.
int fileOf(const std::string& path, const Source& source, const Sources& sources) {
  auto numberOf = [&](const std::string& name) {
    auto isIt = [&](const auto& file) { return file->name == name; };
    auto found = std::ranges::find_if(sources, isIt);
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
void addModules(Analysis& analysis, const syntax::Block& program, const std::vector<Token>& tokens,
                const Source& source) {
  std::map<std::string_view, Loc> modules;
  for (const syntax::StmtPtr& stmt : program) {
    const auto* import = std::get_if<syntax::ImportStmt>(&stmt->node);
    if (!import) continue;
    std::string text = "import ";
    std::string path;
    for (const std::string& part : import->path) {
      text += (path.empty() ? "" : ".") + part;
      path += (path.empty() ? "" : "/") + part;
    }
    const std::string& name = import->name.text;
    if (import->hasAlias) text += " as " + name;
    Loc loc = import->name.loc;
    if (int file = fileOf(path, source, analysis.sources); file >= 0) analysis.modules[loc] = file;
    if (!import->bringsModule()) continue;
    modules[name] = loc;
    Declared declared{Declared::Kind::Module, name, text, loc};
    analysis.uses.declarations.insert_or_assign(loc, std::move(declared));
  }
  bool isImport = false;
  for (size_t i = 0; i + 1 < tokens.size(); ++i) {
    if (tokens[i].kind == Tok::Import) isImport = true;
    if (tokens[i].kind == Tok::Semicolon) isImport = false;
    bool isFirst = i == 0 || tokens[i - 1].kind != Tok::Dot;
    if (isImport || !isFirst || tokens[i + 1].kind != Tok::Dot) continue;
    auto module = modules.find(tokens[i].text);
    if (tokens[i].kind != Tok::Identifier || module == modules.end()) continue;
    analysis.uses.names.insert_or_assign(tokens[i].loc, module->second);
  }
}

// A program that has this file of the library, which cannot be one itself.
Source programWith(const std::string& path) {
  for (const StandardFile& file : standardFiles()) {
    if (loonie::pathOf(file) == path && !isPrelude(file)) {
      return {"", std::format("import std.{};", file.name)};
    }
  }
  return {"", ""};
}

}  // namespace

const Declared* Analysis::declarationOf(Place place) const {
  auto name = uses.names.find(place);
  auto declaration = uses.declarations.find(name == uses.names.end() ? place : Place(name->second));
  return declaration == uses.declarations.end() ? nullptr : &declaration->second;
}

Analysis analyzeFrom(const std::string& start, const std::string& path,
                     const Workspace& workspace) {
  Analysis result;
  result.file = Analysis::kNoFile;
  result.isStart = start == path;
  Options options;
  options.uses = &result.uses;
  options.openFiles = &workspace.texts();
  options.checkLibrary = isStandard(start);
  Source first = isStandard(start) ? programWith(start) : workspace.read(start);
  try {
    Session session(options, std::cerr);
    try {
      session.analyze(session.add(first.name, first.text, first.directory));
    } catch (const CompileError& error) {
      result.errors = error.diagnostics;
    }
    result.sources = session.program().sources;
  } catch (const CompileError& error) {  // in the part of the library that every program has
    result.errors = error.diagnostics;
    for (std::string_view name : kPrelude) {
      Source file = workspace.read(loonie::pathOf({name, ""}));
      result.sources.add(file.name, file.text, file.directory);
    }
  }

  std::set<int> checked;
  for (const auto& [place, _] : result.uses.declarations) checked.insert(place.file);
  for (const auto& source : result.sources) {
    std::string from = pathOf(*source);
    if (from != path && isStandard(from)) continue;
    Diagnostics syntaxErrors;
    std::vector<Token> tokens = tokenize(*source, syntaxErrors);
    syntax::Block program = parse(tokens, syntaxErrors);
    addModules(result, program, tokens, *source);
    bool isUseful = result.isStart || (syntaxErrors.empty() && checked.contains(source->file));
    if (from != path || !isUseful) continue;
    result.file = source->file;
    result.program = std::move(program);
  }
  return result;
}

Analysis analyze(const std::string& path, const Workspace& workspace) {
  Analysis whole = analyzeFrom(workspace.startsOf(path).front(), path, workspace);
  return whole.file == Analysis::kNoFile ? analyzeFrom(path, path, workspace) : std::move(whole);
}

}  // namespace loonie::lsp
