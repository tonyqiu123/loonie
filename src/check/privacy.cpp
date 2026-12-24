// Fields, methods and functions that start with _ belong to the file that declares them.
#include <algorithm>
#include <format>

#include "check/checker.h"

namespace loonie {

constexpr const char* kOwnFile = "a name that starts with _ can only be used in its own file";

bool Checker::isVisible(const std::string& name, Loc declared, Loc used) const {
  if (!name.starts_with('_') || declared.file == used.file) return true;
  // In the REPL every input is a file of its own.
  return repl_ && !isPrelude(declared) && !moduleFiles_.contains(declared.file);
}

// Reports it if code at this place must not use the name.
bool Checker::mayUse(const syntax::Ident& name, Loc declared, const std::string& owner) {
  if (isVisible(name.text, declared, name.loc)) return true;
  error({Code::PrivateName, name.loc, std::format("'{}' of {} is private", name.text, owner),
         kOwnFile});
  return false;
}

// Point(1, 2), as an expression or as a pattern, names all fields without writing them.
bool Checker::mayUseFields(const Declaration& decl, Loc used, bool isPattern) {
  if (!decl.structure) return true;
  bool canSeeAll = std::ranges::all_of(decl.structure->fields, [&](const syntax::Param& field) {
    return isVisible(field.name.text, field.name.loc, used);
  });
  if (canSeeAll) return true;
  auto made = visible_->methods.find("new");
  bool hasNew = made != visible_->methods.end() &&
                std::ranges::any_of(made->second, [&](int number) {
                  const Declaration& method = declarations_[number];
                  return !method.function->hasSelf && method.self->declaration >= 0 &&
                         &declarations_[method.self->declaration] == &decl;
                });
  error({Code::PrivateName, used,
         std::format("'{}' has private fields, so only its own file can {}", decl.name,
                     isPattern ? "take it apart" : std::format("write {}(...)", decl.name)),
         hasNew && !isPattern ? std::format("{}.new() makes one", decl.name) : kOwnFile});
  return false;
}

}  // namespace loonie
