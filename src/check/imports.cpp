// Files that others import, and the names that an import brings in.
#include <algorithm>
#include <format>
#include <utility>
#include <variant>

#include "check/checker.h"

namespace loonie {
namespace {

template <typename... Nodes>
bool isOneOf(const syntax::Stmt& stmt) {
  return (std::holds_alternative<Nodes>(stmt.node) || ...);
}

bool isDeclaration(const syntax::Stmt& stmt) {
  return isOneOf<syntax::ImportStmt, syntax::ConstStmt, syntax::FnStmt, syntax::StructStmt,
                 syntax::EnumStmt, syntax::ImplStmt, syntax::InterfaceStmt>(stmt);
}

}  // namespace

// Only the main file runs. So there is no question of when the statements of the others
// would, and a function that nobody uses costs nothing.
int Checker::addModule(syntax::Block program, const std::vector<int>& imports, bool isStandard,
                       Diagnostics& diagnostics) {
  for (const auto& stmt : program) {
    if (isDeclaration(*stmt)) continue;
    diagnostics.add({Code::OnlyDeclarations, stmt->loc,
                     "an imported file can only declare things",
                     "put this into a function, or into the file that you start"});
  }
  int file = program.empty() ? -1 : program.front()->loc.file;
  moduleFiles_.insert(file);
  diagnostics_ = &diagnostics;
  Module module{&programs_.emplace_back(std::move(program)), isStandard, {}};
  module.names = inModule(prelude_, isStandard, [&] {
    declareNames(*module.program, imports);
    modules_.push_back(std::make_shared<const Names>(exports(file)));
  });
  newModules_.push_back(std::move(module));
  return static_cast<int>(modules_.size()) - 1;
}

void Checker::checkModules(Diagnostics& diagnostics) {
  diagnostics_ = &diagnostics;
  for (Module& module : std::exchange(newModules_, {})) {
    inModule(std::move(module.names), module.isStandard, [&] { statements(*module.program); });
  }
}

Checker::Names Checker::inModule(Names names, bool isStandard,
                                 const std::function<void()>& visit) {
  Names outer = std::exchange(names_, std::move(names));
  // Methods belong to types and not to files. Everybody who has the object can use them.
  names_.methods = std::move(outer.methods);
  bool outerRepl = std::exchange(repl_, false);
  isModule_ = true;
  isStandard_ = isStandard;
  namesSoFar_.reset();
  visit();
  namesSoFar_.reset();
  isModule_ = isStandard_ = false;
  repl_ = outerRepl;
  outer.methods = std::move(names_.methods);
  return std::exchange(names_, std::move(outer));
}

// What the file declares itself, without the names that start with _.
Checker::Names Checker::exports(int file) const {
  Names result;
  auto copy = [&](const auto& from, auto& to, auto locOf) {
    for (const auto& [name, entry] : from) {
      if (locOf(entry).file == file && !name.starts_with('_')) to[name] = entry;
    }
  };
  auto locOfNumber = [&](int number) { return declarations_[number].loc; };
  copy(names_.variables, result.variables, [](const Symbol* symbol) { return symbol->loc; });
  copy(names_.functions, result.functions, locOfNumber);
  copy(names_.types, result.types, locOfNumber);
  copy(names_.interfaces, result.interfaces, [&](int number) { return interfaces_[number].loc; });
  for (const auto& [name, callees] : names_.variants) {
    for (Callee callee : callees) {
      if (result.types.contains(declarations_[callee.declaration].name) &&
          locOfNumber(callee.declaration).file == file) {
        result.variants[name].push_back(callee);
      }
    }
  }
  return result;
}

void Checker::declareImports(const syntax::Block& program, const std::vector<int>& numbers) {
  size_t next = 0;
  for (const auto& stmt : program) {
    const auto* import = std::get_if<syntax::ImportStmt>(&stmt->node);
    if (!import) continue;
    const auto& [loc, name] = import->name;
    const std::shared_ptr<const Names>& module = modules_[numbers[next++]];
    for (const syntax::Ident& ident : import->names) useWithoutModule(ident, name, *module);
    if (!import->bringsModule()) continue;
    if (names_.imports.contains(name) && !repl_) {
      error({Code::AlreadyDeclared, loc,
             std::format("there is an import called '{}' already", name),
             std::format("give one of them another name, as in import {} as other;", name)});
    }
    names_.imports[name] = module;
  }
  namesSoFar_.reset();
}

// For the Point in `import geometry { Point };`.
void Checker::useWithoutModule(const syntax::Ident& ident, const std::string& module,
                               const Names& from) {
  const auto& [loc, name] = ident;
  bool isKnown = false;
  std::optional<Loc> other;
  auto take = [&](const auto& source, auto& target, auto locOf) {
    auto found = source.find(name);
    if (found == source.end()) return;
    isKnown = true;
    recordUse(loc, locOf(found->second));
    if (auto old = target.find(name); old != target.end() && !isPrelude(locOf(old->second))) {
      other = locOf(old->second);
    }
    target[name] = found->second;
  };
  auto locOfNumber = [&](int number) { return declarations_[number].loc; };
  take(from.variables, names_.variables, [](const Symbol* symbol) { return symbol->loc; });
  take(from.functions, names_.functions, locOfNumber);
  take(from.types, names_.types, locOfNumber);
  take(from.interfaces, names_.interfaces, [&](int number) { return interfaces_[number].loc; });
  // A variant can be listed by itself, and an enum brings all of its variants along.
  auto type = from.types.find(name);
  for (const auto& [variant, callees] : from.variants) {
    for (Callee callee : callees) {
      bool isOfType = type != from.types.end() && callee.declaration == type->second;
      if (variant != name && !isOfType) continue;
      isKnown = true;
      if (variant == name) recordUse(loc, callee);
      std::vector<Callee>& known = names_.variants[variant];
      if (std::ranges::find(known, callee) == known.end()) known.push_back(callee);
    }
  }
  if (!isKnown) {
    unknownInModule(loc, module, from, name);
  } else if (other && !repl_) {
    error({Code::AlreadyDeclared, loc, std::format("'{}' is already declared", name),
           std::format("leave it out of the list, and write {}.{} for this one", module, name),
           {{*other, "declared here"}}});
  }
}

void Checker::unknownInModule(Loc loc, const std::string& module, const Names& names,
                              const std::string& name) {
  Candidates known;
  for (const auto& [other, symbol] : names.variables) known.emplace(other, symbol->loc);
  for (const auto& [other, number] : names.types) known.emplace(other, declarations_[number].loc);
  for (const auto& [other, number] : names.interfaces) known.emplace(other, interfaces_[number].loc);
  for (const auto& [other, callees] : names.variants) {
    known.emplace(other, variantLoc(callees.back()));
  }
  error({Code::UndefinedName, loc, std::format("'{}' has no '{}'", module, name),
         name.starts_with('_') ? "a name that starts with _ can only be used in its own file"
                               : suggestFor({loc, name}, known)});
}

const Checker::Names& Checker::namesIn(const std::string& module) const {
  return module.empty() ? *visible_ : *visible_->imports.at(module);
}

std::set<std::string> Checker::imported() const {
  std::set<std::string> result;
  for (const auto& [name, names] : names_.imports) result.insert(name);
  return result;
}

}  // namespace loonie
