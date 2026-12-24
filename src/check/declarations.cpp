// Names and types: declaring them and looking them up.
#include <algorithm>
#include <format>
#include <iterator>
#include <tuple>
#include <utility>

#include "check/builtins.h"
#include "check/checker.h"
#include "check/suggest.h"
#include "optimizer.h"

namespace loonie {
namespace {

using Kind = Type::Kind;

constexpr size_t kMostFields = 255;  // a field is an 8-bit operand in the bytecode

}  // namespace

Block Checker::check(syntax::Block block, Diagnostics& diagnostics) {
  const syntax::Block& program = programs_.emplace_back(std::move(block));
  diagnostics_ = &diagnostics;
  functions_.clear();
  newCopies_.clear();
  reachable_ = true;
  declareStructs(program);
  declareFunctions(program);
  declareConstants(program);
  Block script = statements(program);
  Block result = copies();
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

std::shared_ptr<const Checker::Names> Checker::namesSoFar() {
  if (!namesSoFar_) namesSoFar_ = std::make_shared<Names>(names_);
  return namesSoFar_;
}

// Where a struct with this name is declared, or null if there is none.
const Loc* Checker::placeOfType(const std::string& name) const {
  const Structs& structs = visible_->structs;
  if (auto found = structs.find(name); found != structs.end()) return &found->second->loc;
  auto found = visible_->generics.find(name);
  if (found == visible_->generics.end() || !generics_[found->second].structure) return nullptr;
  return &generics_[found->second].loc;
}

// Struct names first and fields second, so structs can refer to each other.
void Checker::declareStructs(const syntax::Block& program) {
  std::vector<std::pair<const syntax::StructStmt*, Type*>> found;
  std::vector<int> generics;
  for (const auto& stmt : program) {
    const auto* decl = std::get_if<syntax::StructStmt>(&stmt->node);
    if (!decl) continue;
    const auto& [loc, name] = decl->name;
    if (builtinNamed(name) || name == "string" || name == "bool") {
      error({Code::BuiltinName, loc, std::format("'{}' is a builtin name", name)});
      continue;
    }
    if (const Loc* other = placeOfType(name); other && !repl_) {
      error({Code::AlreadyDeclared, loc, std::format("struct '{}' is already declared", name), "",
             {{*other, "first declared here"}}});
      continue;
    }
    // Only a REPL can have older ones.
    names_.variables.erase(name);
    names_.structs.erase(name);
    names_.generics.erase(name);
    if (!decl->typeParams.empty()) {
      generics.push_back(declareGeneric(decl->name, decl->typeParams));
      generics_.back().structure = decl;
      continue;
    }
    Type* type = types_.newStruct(name, loc);
    names_.structs[name] = type;
    found.emplace_back(decl, type);
  }
  namesSoFar_.reset();
  for (int number : generics) generics_[number].names = namesSoFar();
  for (auto& [decl, type] : found) declareFields(decl->fields, *type);
  for (int number : generics) {
    Generic& generic = generics_[number];
    generic.gives = structCopy(number, generic.params, generic.loc);
    for (const FieldInfo& field : generic.gives->fields) generic.takes.push_back(field.type);
  }
}

void Checker::declareFields(const std::vector<syntax::Param>& fields, Type& type) {
  for (const auto& [name, typeSyntax] : fields) {
    bool isNew = true;
    for (const FieldInfo& other : type.fields) {
      if (other.name != name.text) continue;
      isNew = false;
      error({Code::AlreadyDeclared, name.loc,
             std::format("field '{}' is already declared", name.text), "",
             {{other.loc, "first declared here"}}});
    }
    if (!isNew) continue;
    if (type.fields.size() == kMostFields) {
      error({Code::ProgramTooLarge, name.loc,
             std::format("a struct can have at most {} fields", kMostFields)});
      return;
    }
    const Type* fieldType = resolve(*typeSyntax);
    if (fieldType->isRef()) type.refFields.push_back(static_cast<uint8_t>(type.fields.size()));
    type.fields.push_back({name.text, fieldType, name.loc});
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
      if (function.typeParams.empty()) {
        functions_[&function] = declare(function.name, signature(function), Symbol::Kind::Function);
      } else {
        declareGenericFunction(function);
      }
    }
  }
}

Symbol* Checker::declare(const syntax::Ident& name, const Type* type, Symbol::Kind kind) {
  bool topLevel = scopes_.empty();
  Scope& scope = topLevel ? names_.variables : scopes_.back();
  if (topLevel) namesSoFar_.reset();
  if (const Loc* other = placeOfType(name.text)) {
    error({Code::AlreadyDeclared, name.loc,
           std::format("'{}' is already the name of a struct", name.text), "",
           {{*other, "declared here"}}});
  } else if (auto found = scope.find(name.text); found != scope.end() && !(repl_ && topLevel) &&
             !found->second->type->hasError) {
    error({Code::AlreadyDeclared, name.loc,
           std::format("'{}' is already declared in this scope", name.text), "",
           {{found->second->loc, "first declared here"}}});
  }
  Symbol* symbol = newSymbol(name.text, type, kind, name.loc);
  symbol->topLevel = topLevel;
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

ExprPtr Checker::undefined(const syntax::Expr& e, const std::string& name) {
  if (placeOfType(name)) {
    return fail(e, {Code::NotAValue, e.loc, std::format("'{}' is a struct, not a value", name),
                    std::format("create one with {}(...)", name)});
  }
  if (builtinNamed(name)) {
    return fail(e, {Code::NotAValue, e.loc, std::format("builtin '{}' can only be called", name)});
  }
  std::set<std::string> known;
  for (const BuiltinInfo& builtin : kBuiltins) known.emplace(spelling(builtin.id));
  for (const auto& [structName, type] : names_.structs) known.insert(structName);
  for (const auto& [genericName, number] : names_.generics) known.insert(genericName);
  for (const auto& [variable, symbol] : names_.variables) known.insert(variable);
  for (const Scope& scope : scopes_) {
    for (const auto& [variable, symbol] : scope) known.insert(variable);
  }
  // From here on the name exists, with the error type, so it is reported once.
  symbols_.push_back({.name = name, .type = types_.errorType, .loc = e.loc, .topLevel = true});
  names_.variables[name] = &symbols_.back();
  std::string help = suggest(name, known);
  if (inConstant_ && help.empty()) help = "a constant can only use the constants above it";
  return fail(e, {Code::UndefinedName, e.loc, std::format("undefined name '{}'", name), help});
}

const Type* Checker::resolve(const syntax::Type& syntax) {
  switch (syntax.kind) {
    case syntax::Type::Kind::Array: return types_.array(resolve(syntax.args[0]));
    case syntax::Type::Kind::Function:
      return types_.function(resolve(syntax.args), syntax.returns.empty()
                                                       ? types_.voidType
                                                       : resolve(syntax.returns[0]));
    case syntax::Type::Kind::Named: return resolveNamed(syntax);
  }
  return types_.errorType;
}

Checker::Types Checker::resolve(const std::vector<syntax::Type>& types) {
  Types result;
  for (const syntax::Type& type : types) result.push_back(resolve(type));
  return result;
}

const Type* Checker::resolveNamed(const syntax::Type& syntax) {
  const std::string& name = syntax.name;
  const Type* type = nullptr;
  const Structs& structs = visible_->structs;
  const Generics& generics = visible_->generics;
  if (auto found = structs.find(name); found != structs.end()) type = found->second;
  for (const Type* builtin : {types_.intType, types_.floatType, types_.boolType, types_.charType,
                              types_.stringType}) {
    if (builtin->name == name) type = builtin;
  }
  for (size_t i = 0; i < typeNames_.types.size(); ++i) {
    if ((*typeNames_.names)[i].text == name) type = typeNames_.types[i];
  }
  if (type) {
    if (syntax.args.empty()) return type;
    error({Code::TypeArguments, syntax.loc, std::format("'{}' takes no type arguments", name)});
    return types_.errorType;
  }

  auto found = generics.find(name);
  if (found != generics.end() && generics_[found->second].structure) {
    const Generic& generic = generics_[found->second];
    Types args = resolve(syntax.args);
    if (args.size() == generic.params.size()) return structCopy(found->second, args, syntax.loc);
    std::string all;
    for (const Type* param : generic.params) all += (all.empty() ? "" : ", ") + param->name;
    error({Code::TypeArguments, syntax.loc,
           std::format("'{}' takes {}, but got {}", name,
                       count(generic.params.size(), "type argument"), args.size()),
           std::format("it is declared as {}<{}>", name, all)});
    return types_.errorType;
  }

  std::set<std::string> known = {"int", "float", "bool", "char", "string"};
  for (const auto& [structName, struct_] : structs) known.insert(structName);
  for (const auto& [genericName, number] : generics) {
    if (generics_[number].structure) known.insert(genericName);
  }
  error({Code::UnknownType, syntax.loc, std::format("unknown type '{}'", name),
         suggest(name, known)});
  return types_.errorType;
}

const Type* Checker::signature(const syntax::Function& fn) {
  Types params;
  for (const syntax::Param& param : fn.params) params.push_back(resolve(*param.type));
  return types_.function(std::move(params),
                         fn.returnType ? resolve(*fn.returnType) : types_.voidType);
}

}  // namespace loonie
