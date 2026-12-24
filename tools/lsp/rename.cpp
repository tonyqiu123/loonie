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
// declarations are numbered in their order.
std::vector<int> meanings(const Analysis& analysis) {
  std::map<Place, int> numbers;
  for (const auto& [place, _] : analysis.uses.declarations) {
    numbers.emplace(place, static_cast<int>(numbers.size()));
  }
  std::vector<int> result;
  for (const auto& [_, declaration] : analysis.uses.names) {
    auto number = numbers.find(declaration);
    result.push_back(number == numbers.end() ? -1 : number->second);
  }
  return result;
}

}  // namespace

void addPlaces(Places& places, const Analysis& program, Place declaration) {
  auto add = [&](Place place) {
    std::string path = pathOf(*program.sources[place.file]);
    place.file = 0;
    if (!path.empty()) places[path].insert(place);
  };
  add(declaration);
  for (const auto& [place, meaning] : program.uses.names) {
    if (Place(meaning) == declaration) add(place);
  }
}

Renaming::Renaming(const Workspace& workspace, const std::string& path, const Declared& declared)
    : workspace_(workspace),
      path_(path),
      starts_(workspace.startsOf(path)),
      length_(declared.name.size()) {
  for (const std::string& start : starts_) {
    programs_.push_back(analyzeFrom(start, path, workspace));
    const Analysis& program = programs_.back();
    if (program.file == Analysis::kNoFile) continue;
    Place declaration = declared.loc;
    declaration.file = program.file;
    addPlaces(places_, program, declaration);
  }
}

std::string Renaming::problemWith(const std::string& name) const {
  if (!isName(name)) return std::format("'{}' is not a name", name);
  Workspace changed = workspace_;
  for (const auto& [path, places] : places_) {
    const std::string before = workspace_.read(path).text;
    Positions positions(before);
    std::string text = before;
    // From the end, so that the earlier places stay where they are.
    for (auto place = places.rbegin(); place != places.rend(); ++place) {
      text.replace(positions.offset(place->line, place->column), length_, name);
    }
    changed.write(path, std::move(text));
  }
  for (size_t i = 0; i < starts_.size(); ++i) {
    const Analysis& before = programs_[i];
    if (before.file == Analysis::kNoFile) {
      return std::format("{} uses this file and has errors, so it is not known what else to change",
                         workspace_.read(starts_[i]).name);
    }
    Analysis after = analyzeFrom(starts_[i], path_, changed);
    if (after.errors.size() > before.errors.size()) {
      return std::format("with the name '{}' the program has an error: {}", name,
                         after.errors[0].message);
    }
    if (meanings(before) != meanings(after)) {
      return std::format("there is another '{}', and some places would mean that one", name);
    }
  }
  return "";
}

}  // namespace loonie::lsp
