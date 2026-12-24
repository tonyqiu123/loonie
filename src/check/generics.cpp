// Declarations with type parameters, and the copies for each set of type arguments.
#include <algorithm>
#include <format>
#include <utility>

#include "check/checker.h"

namespace loonie {
namespace {

using Kind = Type::Kind;

// A function that calls itself with [T] in place of T would need copies without end.
// The names of its type arguments get longer each time, which is easy to notice.
constexpr size_t kLongestName = 1000;

}  // namespace

// --- Declarations ---

int Checker::newDeclaration(const syntax::Ident& name, std::vector<syntax::TypeParam> typeParams) {
  Declaration decl{.name = name.text, .loc = name.loc, .typeParams = {}, .params = {}};
  for (const syntax::TypeParam& param : typeParams) {
    for (size_t i = 0; i < decl.params.size(); ++i) {
      if (typeParams[i].text != param.text) continue;
      error({Code::AlreadyDeclared, param.loc,
             std::format("type parameter '{}' is already declared", param.text), "",
             {{typeParams[i].loc, "first declared here"}}});
    }
    record(Declared::Kind::TypeParameter, {param.loc, param.text}, param.text);
    decl.params.push_back(types_.newParameter(param.text));
    declareBounds(param, decl.params.back());
  }
  decl.typeParams = std::move(typeParams);
  declarations_.push_back(std::move(decl));
  return static_cast<int>(declarations_.size()) - 1;
}

void Checker::declareGenericFunction(const syntax::Function& fn) {
  int number = newDeclaration(fn.name, fn.typeParams);
  names_.functions[fn.name.text] = number;
  declared_[&fn] = number;
  Declaration& decl = declarations_[number];
  decl.function = &fn;
  typeNames_ = {decl.typeParams, decl.params};
  const Type* type = signature(fn);
  typeNames_ = {};
  decl.takes = {type->params};
  decl.gives = type->returnType;
  declare(fn.name, type, Symbol::Kind::Generic);
  recordFunction(fn, type->params, type->returnType);
}

// Finds the errors that do not depend on the type arguments. The standard library has none,
// which a unit test makes sure of, so programs do not wait for this part of it.
void Checker::checkBody(Declaration& decl) {
  decl.names = namesSoFar();
  if (isStandard_ && trustsLibrary_) return;
  typeNames_ = {decl.typeParams, decl.params};
  function(*decl.function, decl.takes[0], decl.gives);
  typeNames_ = {};
}

// --- Copies ---

bool Checker::acceptsTypeArguments(Declaration& decl, const Types& args, Loc loc) {
  if (decl.isEndless || std::ranges::any_of(args, &Type::hasError)) return false;
  size_t length = 0;
  for (const Type* arg : args) length += arg->name.size();
  // The prelude only wraps what the program gives it, as in Option<Endless<[T]>>, so the
  // type of the program should reach its limit first.
  if (length <= (isPrelude(decl.loc) ? 2 * kLongestName : kLongestName)) return true;
  decl.isEndless = true;
  isQuiet_ = false;
  error({Code::EndlessTypes, loc,
         std::format("the type arguments of '{}' never stop growing", decl.name),
         "a generic function or type uses itself with a larger type each time"});
  return false;
}

Symbol* Checker::functionCopy(int number, const Types& args, Loc loc) {
  Declaration& decl = declarations_[number];
  Symbol* copy = decl.functions[args];
  if (!copy) {
    if (!acceptsTypeArguments(decl, args, loc)) return nullptr;
    Types params;
    for (const Type* type : decl.takes[0]) params.push_back(substitute(type, decl, args));
    const Type* type = types_.function(params, substitute(decl.gives, decl, args));
    // Such as map<int, string>, or Stack<int>.push for a method.
    std::string name = decl.self ? substitute(decl.self, decl, args)->name + "." : "";
    Types own(args.begin() + static_cast<std::ptrdiff_t>(decl.selfParams), args.end());
    name += withArguments(decl.name, own);
    copy = newSymbol(std::move(name), type, Symbol::Kind::Function, decl.loc);
    copy->depth = 0;
    copy->topLevel = true;
    decl.functions[args] = copy;
  }
  // In a generic function the arguments can still be parameters. That copy is never
  // made. In a REPL an earlier line may have made this one, and then it has a slot.
  bool isReal = std::ranges::none_of(args, &Type::hasParameter);
  bool isWaiting = std::ranges::find(newCopies_, copy, &Copy::symbol) != newCopies_.end();
  if (isReal && copy->slot < 0 && !isWaiting) newCopies_.push_back({number, args, copy});
  return copy;
}

// The functions that calls have asked for. Checking one can ask for more.
Block Checker::copies() {
  Block result;
  uses_ = nullptr;  // the bodies have been checked before, with the type parameters
  for (size_t i = 0; i < newCopies_.size() && diagnostics_->empty(); ++i) {
    Copy copy = newCopies_[i];
    const Declaration& decl = declarations_[copy.number];
    const syntax::Function& fn = *decl.function;
    typeNames_ = {decl.typeParams, copy.args};
    visible_ = decl.names.get();
    FnStmt stmt{function(fn, copy.symbol->type->params, copy.symbol->type->returnType),
                copy.symbol};
    typeNames_ = {};
    visible_ = &names_;
    stmt.function->name = copy.symbol->name;
    result.push_back(std::make_unique<Stmt>(Stmt{fn.name.loc, {}, std::move(stmt)}));
  }
  return result;
}

// --- Types with parameters ---

// `type` with the generic's parameters replaced. A null argument is still unknown.
const Type* Checker::substitute(const Type* type, const Declaration& decl, const Types& args) {
  if (!type->hasParameter) return type;
  auto all = [&](const Types& types) {
    Types result;
    for (const Type* part : types) result.push_back(substitute(part, decl, args));
    return result;
  };
  switch (type->kind) {
    case Kind::Parameter:
      for (size_t i = 0; i < args.size(); ++i) {
        if (decl.params[i] == type) return args[i] ? args[i] : types_.unknownType;
      }
      return type;
    case Kind::Array: return types_.array(substitute(type->element, decl, args));
    case Kind::Function:
      return types_.function(all(type->params), substitute(type->returnType, decl, args));
    case Kind::Struct:
    case Kind::Enum: return typeCopy(type->declaration, all(type->args), type->loc);
    default: return type;
  }
}

// Compares `type` with `pattern`, which can contain the generic's parameters, and
// fills in the ones in `args` that are not known yet. False if they do not fit. A hint can
// also be a type of which only a part is known, such as Pair<int, _>.
bool Checker::match(const Type* pattern, const Type* type, const Declaration& decl, Types& args,
                    bool isHint) {
  if (type->hasError || pattern->hasError || type->is(Kind::Unknown)) return true;
  if (!pattern->hasParameter && !type->hasUnknown) return type == pattern;
  if (pattern->is(Kind::Parameter)) {
    for (size_t i = 0; i < args.size(); ++i) {
      if (decl.params[i] != pattern) continue;
      if (type->is(Kind::Void)) return false;
      if (type->hasUnknown) {
        if (isHint && !args[i]) args[i] = type;
        return true;
      }
      if (!args[i]) args[i] = type;
      return args[i] == type || args[i]->hasError;
    }
    return type == pattern;
  }
  if (type->kind != pattern->kind || type->declaration != pattern->declaration) return false;
  auto all = [&](const Types& patterns, const Types& types) {
    if (patterns.size() != types.size()) return false;
    for (size_t i = 0; i < types.size(); ++i) {
      if (!match(patterns[i], types[i], decl, args, isHint)) return false;
    }
    return true;
  };
  switch (type->kind) {
    case Kind::Array: return match(pattern->element, type->element, decl, args, isHint);
    case Kind::Struct:
    case Kind::Enum: return all(pattern->args, type->args);
    case Kind::Function:
      return all(pattern->params, type->params) &&
             match(pattern->returnType, type->returnType, decl, args, isHint);
    default: return type == pattern;
  }
}

}  // namespace loonie
