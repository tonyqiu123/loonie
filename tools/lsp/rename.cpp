#include "lsp/rename.h"

#include <format>
#include <map>

#include "lsp/positions.h"
#include "syntax/lexer.h"

namespace loonie::lsp {
namespace {

bool isName(const std::string& text) {
  Diagnostics diagnostics;
  Source source{"", text};
  std::vector<Token> tokens = tokenize(source, diagnostics);
  return diagnostics.empty() && tokens.size() == 2 && tokens[0].kind == Tok::Identifier &&
         tokens[0].text == text;
}

// What the names stand for, without their places, which move when a name gets longer: the
// declarations of this file are numbered in their order.
std::vector<Place> meanings(const Analysis& analysis) {
  std::map<Place, int> numbers;
  for (const auto& [place, declared] : analysis.uses.declarations) {
    if (place.file == analysis.file) numbers.emplace(place, static_cast<int>(numbers.size()));
  }
  std::vector<Place> result;
  for (const auto& [place, declaration] : analysis.uses.names) {
    if (place.file != analysis.file) continue;
    auto number = numbers.find(declaration);
    result.push_back(number == numbers.end() ? Place(declaration) : Place({number->second, 0, 0, -1}));
  }
  return result;
}

}  // namespace

std::string problemWithRename(const Source& source, const Workspace& workspace,
                              const Analysis& before, const std::vector<Loc>& places,
                              const std::string& name) {
  if (!isName(name)) return std::format("'{}' is not a name", name);
  Source changed = source;
  Positions positions(source.text);
  // From the end, so that the earlier places stay where they are.
  for (auto place = places.rbegin(); place != places.rend(); ++place) {
    changed.text.replace(positions.offset(*place), place->length, name);
  }
  Analysis after = analyze(changed, workspace);
  if (after.errors.size() > before.errors.size()) {
    return std::format("with the name '{}' the program has an error: {}", name,
                       after.errors[0].message);
  }
  if (meanings(before) != meanings(after)) {
    return std::format("there is another '{}', and some places would mean that one", name);
  }
  return "";
}

}  // namespace loonie::lsp
