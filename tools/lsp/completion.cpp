#include "lsp/completion.h"

#include <array>
#include <cctype>
#include <map>
#include <span>
#include <string>
#include <vector>

#include "lsp/analysis.h"
#include "lsp/builtin_help.h"
#include "lsp/positions.h"
#include "standard_library.h"
#include "syntax/lexer.h"

// The checker knows what exists wherever it finds a name that does not, because it suggests
// something similar. So this puts such a name where the cursor is, and checks the program.

namespace loonie::lsp {
namespace {

// Behind Shape. a capital letter asks for a variant, and a small one for a function.
constexpr std::array kUnknownNames = {"loonie_completes_this", "Loonie_completes_this"};

// Numbers from the protocol.
enum class ItemKind {
  Method = 2, Function = 3, Field = 5, Variable = 6, Interface = 8, Module = 9, Enum = 13,
  Keyword = 14, EnumMember = 20, Constant = 21, Struct = 22, TypeParameter = 25,
};

ItemKind itemKind(Declared::Kind kind) {
  switch (kind) {
    case Declared::Kind::Variable: return ItemKind::Variable;
    case Declared::Kind::Constant: return ItemKind::Constant;
    case Declared::Kind::Function: return ItemKind::Function;
    case Declared::Kind::Method: return ItemKind::Method;
    case Declared::Kind::Struct: return ItemKind::Struct;
    case Declared::Kind::Enum: return ItemKind::Enum;
    case Declared::Kind::Variant: return ItemKind::EnumMember;
    case Declared::Kind::Field: return ItemKind::Field;
    case Declared::Kind::Interface: return ItemKind::Interface;
    case Declared::Kind::TypeParameter: return ItemKind::TypeParameter;
    case Declared::Kind::Module: return ItemKind::Module;
  }
  return ItemKind::Variable;
}

// Names of this file first, then those of others, then words of the language.
Json item(const std::string& name, ItemKind kind, const std::string& detail, char order) {
  return Json::Object{{"label", name},
                      {"kind", static_cast<int>(kind)},
                      {"detail", detail},
                      {"sortText", order + name}};
}

std::vector<std::string_view> keywords() {
  std::vector<std::string_view> words;
  for (std::string_view text : {
#define X(kind, text) text,
           LOONIE_TOKENS(X)
#undef X
       }) {
    if (!text.empty() && std::isalpha(static_cast<unsigned char>(text[0]))) words.push_back(text);
  }
  return words;
}

// What may be missing behind the cursor while a line is being typed: the brackets that are
// open, and the end of the statement.
std::vector<std::string> endings(std::string_view line) {
  std::string closing;
  for (char c : line) {
    if (c == '(') closing.insert(0, ")");
    if (c == '[') closing.insert(0, "]");
    if ((c == ')' || c == ']') && !closing.empty()) closing.erase(0, 1);
  }
  return {"", ";", closing + ";", closing + " {}"};
}

using Items = std::map<std::string, Json>;

// What the checker would have suggested for `unknown`, written in place of the word between
// `begin` and `end`. Nothing if this makes no sense there, as in a comment. A name that is no
// member of something can also be the one of a module.
Items suggestions(const std::string& path, const Workspace& workspace, size_t begin, size_t end,
                  const std::string& unknown, bool isMember) {
  std::string text = workspace.read(path).text.replace(begin, end - begin, unknown);
  Workspace changed = workspace;
  changed.write(path, text);
  Analysis analysis = analyze(path, changed);
  Loc loc = Positions(text).loc(begin, begin);
  loc.file = analysis.file;
  auto missing = analysis.uses.missing.find(loc);
  if (missing == analysis.uses.missing.end()) return {};

  Items items;
  for (const auto& [name, declaration] : missing->second) {
    auto declared = analysis.uses.declarations.find(declaration);
    if (declared == analysis.uses.declarations.end()) {
      const BuiltinHelp* help = helpFor(name);
      items[name] = help ? item(name, ItemKind::Function, std::string(help->signature), '1')
                         : item(name, ItemKind::Keyword, "", '1');
    } else {
      items[name] = item(name, itemKind(declared->second.kind), declared->second.text,
                         declaration.file == analysis.file ? '0' : '1');
    }
  }
  for (const auto& [place, declared] : analysis.uses.declarations) {
    bool isModule = declared.kind == Declared::Kind::Module && place.file == analysis.file;
    if (isMember || !isModule) continue;
    items[declared.name] = item(declared.name, ItemKind::Module, declared.text, '0');
  }
  return items;
}

// What can follow `import std.`
Items standardModules() {
  Items items;
  for (const StandardFile& file : standardFiles()) {
    std::string name(file.name);
    if (!isPrelude(file)) items[name] = item(name, ItemKind::Module, "import std." + name, '0');
  }
  return items;
}

}  // namespace

Json completions(const std::string& path, const Workspace& workspace, size_t begin, size_t end) {
  std::string text = workspace.read(path).text;
  size_t lineStart = begin == 0 ? 0 : text.rfind('\n', begin - 1) + 1;
  std::string_view line = std::string_view(text).substr(lineStart, begin - lineStart);
  bool isMember = line.ends_with('.');

  Items items;
  if (line == "import std.") items = standardModules();
  for (std::string unknown : std::span(kUnknownNames).first(isMember ? 2 : 1)) {
    for (const std::string& ending : endings(line)) {
      Items found = suggestions(path, workspace, begin, end, unknown + ending, isMember);
      if (found.empty()) continue;
      items.merge(found);
      break;
    }
  }
  bool isStatement = line.find_first_not_of(" \t") == line.npos;
  if (!isMember && (isStatement || !items.empty())) {
    for (std::string_view word : keywords()) {
      items.emplace(word, item(std::string(word), ItemKind::Keyword, "", '2'));
    }
  }
  Json::Array out;
  for (auto& [name, item] : items) out.push_back(std::move(item));
  return out;
}

}  // namespace loonie::lsp
