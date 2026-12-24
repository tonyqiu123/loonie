// Names: declaring them and looking them up.
#include <algorithm>
#include <format>
#include <iterator>
#include <tuple>
#include <utility>

#include "check/builtins.h"
#include "check/checker.h"
#include "library.h"
#include "optimizer.h"

namespace loonie {
namespace {

// "a struct" or "an enum"
std::string_view kindOf(const syntax::EnumStmt* enumeration) {
  return enumeration ? "an enum" : "a struct";
}

}  // namespace

Block Checker::check(syntax::Block block, const std::vector<int>& imports,
                     Diagnostics& diagnostics) {
  const syntax::Block& program = programs_.emplace_back(std::move(block));
  diagnostics_ = &diagnostics;
  functions_.clear();
  declared_.clear();
  newCopies_.clear();
  reachable_ = true;
  declareNames(program, imports);
  Block script = statements(program);
  if (isModule_) return {};
  Block result = copies();
  types_.finish();
  std::ranges::move(script, std::back_inserter(result));
  // A copy stands where its function is declared, so that every `let` it can see comes
  // before it. Copies of functions from other files stand before the whole script.
  auto place = [&](const StmtPtr& stmt) {
    const Loc& loc = stmt->loc;
    return std::tuple(loc.file == program.front()->loc.file, loc.line, loc.column);
  };
  std::ranges::stable_sort(result, {}, place);
  return result;
}

void Checker::declareNames(const syntax::Block& program, const std::vector<int>& imports) {
  declareImports(program, imports);
  declareInterfaces(program);
  declareTypes(program);
  declareInterfaceFunctions();
  declareFunctions(program);
  declareConstants(program);
}

std::shared_ptr<const Checker::Names> Checker::namesSoFar() {
  if (!namesSoFar_) namesSoFar_ = std::make_shared<Names>(names_);
  return namesSoFar_;
}

void Checker::restore(Names names) {
  names_ = std::move(names);
  namesSoFar_.reset();
  newModules_.clear();
}

void Checker::addPrelude(std::vector<syntax::Block> files, Diagnostics& diagnostics) {
  isModule_ = isStandard_ = true;
  for (syntax::Block& file : files) {
    lastPreludeFile_ = file.front()->loc.file;
    check(std::move(file), {}, diagnostics);
    // The first file declares these, and the others write T? already.
    option_ = names_.types.at("Option");
    result_ = names_.types.at("Result");
    compared_ = names_.functions.at("_compared");
  }
  isModule_ = isStandard_ = false;
  auto isPrivate = [](const auto& entry) { return entry.first.starts_with('_'); };
  std::erase_if(names_.variables, isPrivate);
  std::erase_if(names_.functions, isPrivate);
  namesSoFar_.reset();
  prelude_ = names_;
}

// The names of structs and enums first and what is inside second, so that they can refer
// to each other.
void Checker::declareTypes(const syntax::Block& program) {
  std::vector<int> found;
  for (const auto& stmt : program) {
    const auto* structure = std::get_if<syntax::StructStmt>(&stmt->node);
    const auto* enumeration = std::get_if<syntax::EnumStmt>(&stmt->node);
    if (!structure && !enumeration) continue;
    const syntax::Ident& ident = structure ? structure->name : enumeration->name;
    const auto& [loc, name] = ident;
    if (builtinNamed(name) || name == "string" || name == "bool") {
      error({Code::BuiltinName, loc, std::format("'{}' is a builtin name", name)});
      continue;
    }
    const Declaration* other = typeNamed(name);
    if (other && !isPrelude(other->loc) && !repl_) {
      error({Code::AlreadyDeclared, loc,
             std::format("{} '{}' is already declared", structure ? "struct" : "enum", name), "",
             {{other->loc, "first declared here"}}});
      continue;
    }
    // Only a REPL can have older ones.
    names_.variables.erase(name);
    names_.functions.erase(name);
    int number = newDeclaration(ident, structure ? structure->typeParams : enumeration->typeParams);
    declarations_[number].structure = structure;
    declarations_[number].enumeration = enumeration;
    names_.types[name] = number;
    found.push_back(number);
    if (!enumeration) continue;
    for (size_t i = 0; i < enumeration->variants.size(); ++i) {
      const std::string& variant = enumeration->variants[i].name.text;
      names_.variants[variant].push_back({number, static_cast<int>(i)});
    }
  }
  namesSoFar_.reset();
  for (int number : found) declarations_[number].names = namesSoFar();
  for (int number : found) {
    completeType(declarations_[number], number);
    recordType(declarations_[number]);
  }
  for (int number : found) {
    const Declaration& decl = declarations_[number];
    Types asking;
    if (canExist(decl.gives, asking)) continue;
    error({Code::CannotExist, decl.loc,
           std::format("every {0} would need another {0} first, so there can never be one", decl.name),
           "write ? behind the type of a part that may be missing, as in next: Node?"});
  }
}

// In the order of the source, so a constant can use the ones above it.
void Checker::declareConstants(const syntax::Block& program) {
  for (const auto& stmt : program) {
    if (const auto* decl = std::get_if<syntax::ConstStmt>(&stmt->node)) declareConstant(*decl);
  }
}

void Checker::declareConstant(const syntax::ConstStmt& decl) {
  const std::string& name = decl.name.text;
  const Type* want = decl.type ? resolve(*decl.type) : nullptr;
  inConstant_ = true;
  ExprPtr value = want ? expect(*decl.init, want, std::format("the value of '{}'", name))
                       : infer(*decl.init);
  inConstant_ = false;
  foldConstants(*value);
  if (!isLiteral(*value) && !value->type->hasError) {
    error({Code::NotConstant, value->loc,
           std::format("the value of '{}' has to be known at compile time", name),
           "it can use literals, other constants and operators; use let for the rest"});
    value->type = types_.errorType;
  }
  Symbol* symbol = declare(decl.name, value->type, Symbol::Kind::Constant);
  std::visit(
      [&](auto& literal) {
        if constexpr (std::is_assignable_v<decltype(symbol->constant)&, decltype(literal)>) {
          symbol->constant = literal;
        }
      },
      value->node);
}

// Top-level functions are declared before any body is checked, so they can call
// each other in any order.
void Checker::declareFunctions(const syntax::Block& program) {
  for (const auto& stmt : program) {
    if (const auto* fn = std::get_if<syntax::FnStmt>(&stmt->node)) {
      const syntax::Function& function = *fn->function;
      if (function.isExtern) {
        declareExtern(function);
      } else if (function.typeParams.empty() && !isModule_) {
        const Type* type = signature(function);
        functions_[&function] = declare(function.name, type, Symbol::Kind::Function);
        recordFunction(function, type->params, type->returnType);
      } else {
        declareGenericFunction(function);
      }
    } else if (const auto* impl = std::get_if<syntax::ImplStmt>(&stmt->node)) {
      declareMethods(*impl);
    }
  }
}

void Checker::declareExtern(const syntax::Function& fn) {
  int number = libraryNumber(fn.name.text);
  if (!isStandard_ || number < 0) {
    error({Code::NotExternal, fn.name.loc,
           "only the standard library can declare external functions",
           "the compiler has to know what is behind them"});
    return;
  }
  const Type* type = signature(fn);
  declare(fn.name, type, Symbol::Kind::Library)->library = number;
  recordFunction(fn, type->params, type->returnType);
}

Symbol* Checker::declare(const syntax::Ident& name, const Type* type, Symbol::Kind kind) {
  bool topLevel = scopes_.empty();
  Scope& scope = topLevel ? names_.variables : scopes_.back();
  if (topLevel) namesSoFar_.reset();
  const Declaration* other = typeNamed(name.text);
  if (names_.imports.contains(name.text) && !repl_) {
    error({Code::AlreadyDeclared, name.loc,
           std::format("'{}' is already the name of an import", name.text),
           std::format("give the import another name, as in import {} as other;", name.text)});
  } else if (other && !isPrelude(other->loc)) {
    error({Code::AlreadyDeclared, name.loc,
           std::format("'{}' is already the name of {}", name.text, kindOf(other->enumeration)), "",
           {{other->loc, "declared here"}}});
  } else if (auto found = scope.find(name.text); found != scope.end() && !(repl_ && topLevel) &&
             !found->second->type->hasError && !isPrelude(found->second->loc)) {
    error({Code::AlreadyDeclared, name.loc,
           std::format("'{}' is already declared in this scope", name.text), "",
           {{found->second->loc, "first declared here"}}});
  }
  Symbol* symbol = newSymbol(name.text, type, kind, name.loc);
  symbol->topLevel = topLevel;
  if (uses_) {
    bool isConstant = kind == Symbol::Kind::Constant;
    record(isConstant ? Declared::Kind::Constant : Declared::Kind::Variable, name,
           std::format("{}{}: {}", isConstant ? "const " : "", name.text, type->name));
  }
  return scope[name.text] = symbol;
}

Symbol* Checker::newSymbol(std::string name, const Type* type, Symbol::Kind kind, Loc loc) {
  symbols_.push_back({.name = std::move(name),
                      .type = type,
                      .kind = kind,
                      .loc = loc,
                      .depth = static_cast<int>(returnTypes_.size())});
  return &symbols_.back();
}

Symbol* Checker::lookup(const std::string& name) {
  Symbol* symbol = nullptr;
  for (auto scope = scopes_.rbegin(); scope != scopes_.rend() && !symbol; ++scope) {
    if (auto found = scope->find(name); found != scope->end()) symbol = found->second;
  }
  if (!symbol) {
    auto found = visible_->variables.find(name);
    if (found == visible_->variables.end()) return nullptr;
    symbol = found->second;
  }
  bool isOutside = symbol->depth < static_cast<int>(returnTypes_.size());
  if (isOutside && symbol->kind != Symbol::Kind::Constant) symbol->captured = true;
  return symbol;
}

Symbol* Checker::lookup(const syntax::Name& name) {
  if (name.module.empty()) return lookup(name.name);
  const Scope& names = namesIn(name.module).variables;
  auto found = names.find(name.name);
  return found == names.end() ? nullptr : found->second;
}

ExprPtr Checker::undefined(const syntax::Expr& e, const syntax::Name& n) {
  std::string name = n.module.empty() ? n.name : n.module + "." + n.name;
  if (const Declaration* decl = typeNamed(n.name, n.module)) {
    std::string help = decl->structure
                           ? std::format("create one with {}(...)", name)
                           : std::format("name a variant, as in {}.{}", name,
                                         decl->enumeration->variants[0].name.text);
    return fail(e, {Code::NotAValue, e.loc,
                    std::format("'{}' is {}, not a value", name, kindOf(decl->enumeration)), help});
  }
  if (!n.module.empty()) {
    unknownInModule(e.loc, n.module, namesIn(n.module), n.name);
    return placeholder(e, types_.errorType);
  }
  if (builtinNamed(name)) {
    return fail(e, {Code::NotAValue, e.loc, std::format("builtin '{}' can only be called", name)});
  }
  Candidates known;
  for (auto scope = scopes_.rbegin(); scope != scopes_.rend(); ++scope) {
    for (const auto& [variable, symbol] : *scope) known.emplace(variable, symbol->loc);
  }
  for (const auto& [variable, symbol] : names_.variables) known.emplace(variable, symbol->loc);
  for (const auto& [typeName, number] : names_.types) {
    known.emplace(typeName, declarations_[number].loc);
  }
  for (const auto& [variant, callees] : names_.variants) {
    known.emplace(variant, variantLoc(callees.back()));
  }
  for (const BuiltinInfo& builtin : kBuiltins) known.emplace(spelling(builtin.id), kNoLoc);
  // From here on the name exists, with the error type, so it is reported once.
  symbols_.push_back({.name = name, .type = types_.errorType, .loc = e.loc, .topLevel = true});
  names_.variables[name] = &symbols_.back();
  std::string help = suggestFor({e.loc, name}, known);
  if (inConstant_ && help.empty()) help = "a constant can only use the constants above it";
  if (name == "nil" || name == "null") {
    help = "a value that may be missing has a type such as int?, and is Some(x) or None";
  }
  return fail(e, {Code::UndefinedName, e.loc, std::format("undefined name '{}'", name), help});
}

}  // namespace loonie
