// Names and types: declaring them and looking them up.
#include <format>

#include "check/builtins.h"
#include "check/checker.h"
#include "check/suggest.h"
#include "optimizer.h"

namespace loonie {
namespace {

using Kind = Type::Kind;

constexpr size_t kMostFields = 255;  // a field is an 8-bit operand in the bytecode

}  // namespace

Block Checker::check(const syntax::Block& program, Diagnostics& diagnostics) {
  diagnostics_ = &diagnostics;
  functions_.clear();
  reachable_ = true;
  declareStructs(program);
  declareFunctions(program);
  declareConstants(program);
  return statements(program);
}

void Checker::restore(Names names) {
  scopes_.assign(1, std::move(names.variables));
  structs_ = std::move(names.structs);
}

// Struct names first and fields second, so structs can refer to each other.
void Checker::declareStructs(const syntax::Block& program) {
  std::vector<std::pair<const syntax::StructStmt*, Type*>> found;
  for (const auto& stmt : program) {
    const auto* decl = std::get_if<syntax::StructStmt>(&stmt->node);
    if (!decl) continue;
    const auto& [loc, name] = decl->name;
    if (builtinNamed(name) || name == "string" || name == "bool") {
      error({Code::BuiltinName, loc, std::format("'{}' is a builtin name", name)});
      continue;
    }
    if (auto other = structs_.find(name); other != structs_.end() && !repl_) {
      error({Code::AlreadyDeclared, loc, std::format("struct '{}' is already declared", name), "",
             {{other->second->loc, "first declared here"}}});
      continue;
    }
    Type* type = types_.newStruct(name, loc);
    structs_[name] = type;
    scopes_.front().erase(name);  // only matters in a REPL
    found.emplace_back(decl, type);
  }
  for (auto& [decl, type] : found) declareFields(*decl, *type);
}

void Checker::declareFields(const syntax::StructStmt& decl, Type& type) {
  for (const auto& [name, typeSyntax] : decl.fields) {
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
    const Type* fieldType = resolve(typeSyntax);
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
      functions_[&function] = declare(function.name, signature(function), Symbol::Kind::Function);
    }
  }
}

Symbol* Checker::declare(const syntax::Ident& name, const Type* type, Symbol::Kind kind) {
  bool topLevel = scopes_.size() == 1;
  Scope& scope = scopes_.back();
  if (auto found = structs_.find(name.text); found != structs_.end()) {
    error({Code::AlreadyDeclared, name.loc,
           std::format("'{}' is already the name of a struct", name.text), "",
           {{found->second->loc, "declared here"}}});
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
  for (auto scope = scopes_.rbegin(); scope != scopes_.rend(); ++scope) {
    if (auto found = scope->find(name); found != scope->end()) {
      Symbol* symbol = found->second;
      bool isOutside = symbol->depth < static_cast<int>(returnTypes_.size());
      if (isOutside && symbol->kind != Symbol::Kind::Constant) symbol->captured = true;
      return symbol;
    }
  }
  return nullptr;
}

ExprPtr Checker::undefined(const syntax::Expr& e, const std::string& name) {
  if (structs_.contains(name)) {
    return fail(e, {Code::NotAValue, e.loc, std::format("'{}' is a struct, not a value", name),
                    std::format("create one with {}(...)", name)});
  }
  if (builtinNamed(name)) {
    return fail(e, {Code::NotAValue, e.loc, std::format("builtin '{}' can only be called", name)});
  }
  std::set<std::string> known;
  for (const BuiltinInfo& builtin : kBuiltins) known.emplace(spelling(builtin.id));
  for (const auto& [structName, type] : structs_) known.insert(structName);
  for (const Scope& scope : scopes_) {
    for (const auto& [variable, symbol] : scope) known.insert(variable);
  }
  // From here on the name exists, with the error type, so it is reported once.
  symbols_.push_back({.name = name, .type = types_.errorType, .loc = e.loc, .topLevel = true});
  scopes_.front()[name] = &symbols_.back();
  std::string help = suggest(name, known);
  if (inConstant_ && help.empty()) help = "a constant can only use the constants above it";
  return fail(e, {Code::UndefinedName, e.loc, std::format("undefined name '{}'", name), help});
}

const Type* Checker::resolve(const syntax::Type& syntax) {
  switch (syntax.kind) {
    case syntax::Type::Kind::Array: return types_.array(resolve(syntax.args[0]));
    case syntax::Type::Kind::Function: {
      std::vector<const Type*> params;
      for (const syntax::Type& param : syntax.args) params.push_back(resolve(param));
      return types_.function(std::move(params),
                             syntax.returns.empty() ? types_.voidType : resolve(syntax.returns[0]));
    }
    case syntax::Type::Kind::Named: break;
  }
  for (const Type* type : {types_.intType, types_.floatType, types_.boolType, types_.charType,
                           types_.stringType}) {
    if (type->name == syntax.name) return type;
  }
  if (auto found = structs_.find(syntax.name); found != structs_.end()) return found->second;
  std::set<std::string> known = {"int", "float", "bool", "char", "string"};
  for (const auto& [name, type] : structs_) known.insert(name);
  error({Code::UnknownType, syntax.loc, std::format("unknown type '{}'", syntax.name),
         suggest(syntax.name, known)});
  return types_.errorType;
}

const Type* Checker::signature(const syntax::Function& fn) {
  std::vector<const Type*> params;
  for (const syntax::Param& param : fn.params) params.push_back(resolve(param.type));
  return types_.function(std::move(params),
                         fn.returnType ? resolve(*fn.returnType) : types_.voidType);
}

}  // namespace loonie
