// Generic functions and structs: the copies for each set of type arguments, and how
// a call finds out which copy it needs.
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

std::string withArguments(const std::string& name, const std::vector<const Type*>& args) {
  std::string text = name + "<";
  for (size_t i = 0; i < args.size(); ++i) text += (i ? ", " : "") + args[i]->name;
  return text + ">";
}

bool hasUnknown(const std::vector<const Type*>& args) {
  return std::ranges::any_of(args, [](const Type* arg) { return !arg; });
}

}  // namespace

// --- Declarations ---

int Checker::declareGeneric(const syntax::Ident& name,
                            const std::vector<syntax::Ident>& typeParams) {
  Generic generic{.name = name.text, .loc = name.loc, .params = {}};
  for (const syntax::Ident& param : typeParams) {
    for (size_t i = 0; i < generic.params.size(); ++i) {
      if (typeParams[i].text != param.text) continue;
      error({Code::AlreadyDeclared, param.loc,
             std::format("type parameter '{}' is already declared", param.text), "",
             {{typeParams[i].loc, "first declared here"}}});
    }
    generic.params.push_back(types_.newParameter(param.text));
  }
  int number = static_cast<int>(generics_.size());
  generics_.push_back(std::move(generic));
  names_.generics[name.text] = number;
  return number;
}

void Checker::declareGenericFunction(const syntax::Function& fn) {
  int number = declareGeneric(fn.name, fn.typeParams);
  Generic& generic = generics_[number];
  generic.function = &fn;
  typeNames_ = {&fn.typeParams, generic.params};
  const Type* type = signature(fn);
  typeNames_ = {};
  generic.takes = type->params;
  generic.gives = type->returnType;
  declare(fn.name, type, Symbol::Kind::Generic);
}

// --- Copies ---

bool Checker::acceptsTypeArguments(Generic& generic, const Types& args, Loc loc) {
  if (generic.isEndless || std::ranges::any_of(args, &Type::hasError)) return false;
  size_t length = 0;
  for (const Type* arg : args) length += arg->name.size();
  if (length <= kLongestName) return true;
  generic.isEndless = true;
  isQuiet_ = false;
  error({Code::EndlessTypes, loc,
         std::format("the type arguments of '{}' never stop growing", generic.name),
         "a generic function or struct uses itself with a larger type each time"});
  return false;
}

const Type* Checker::structCopy(int number, const Types& args, Loc loc) {
  Generic& generic = generics_[number];
  if (auto found = generic.structs.find(args); found != generic.structs.end()) {
    return found->second;
  }
  if (!acceptsTypeArguments(generic, args, loc)) return types_.errorType;
  Type* copy = types_.newStruct(withArguments(generic.name, args), generic.loc, number, args);
  generic.structs[args] = copy;  // before the fields, which can use the struct itself

  // The first copy is the declaration itself, with its own parameters as arguments.
  // Only that one reports what is wrong with the fields.
  bool outerQuiet = std::exchange(isQuiet_, args != generic.params);
  TypeNames outerNames =
      std::exchange(typeNames_, TypeNames{&generic.structure->typeParams, args});
  const Names* outerVisible = std::exchange(visible_, generic.names.get());
  declareFields(generic.structure->fields, *copy);
  visible_ = outerVisible;
  typeNames_ = std::move(outerNames);
  isQuiet_ = outerQuiet;
  return copy;
}

Symbol* Checker::functionCopy(int number, const Types& args, Loc loc) {
  Generic& generic = generics_[number];
  Symbol* copy = generic.functions[args];
  if (!copy) {
    if (!acceptsTypeArguments(generic, args, loc)) return nullptr;
    Types params;
    for (const Type* type : generic.takes) params.push_back(substitute(type, generic, args));
    const Type* type = types_.function(params, substitute(generic.gives, generic, args));
    copy = newSymbol(withArguments(generic.name, args), type, Symbol::Kind::Function, generic.loc);
    copy->depth = 0;
    copy->topLevel = true;
    generic.functions[args] = copy;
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
  for (size_t i = 0; i < newCopies_.size() && diagnostics_->empty(); ++i) {
    Copy copy = newCopies_[i];
    const Generic& generic = generics_[copy.number];
    const syntax::Function& fn = *generic.function;
    typeNames_ = {&fn.typeParams, copy.args};
    visible_ = generic.names.get();
    FnStmt stmt{function(fn, copy.symbol->type->params, copy.symbol->type->returnType),
                copy.symbol};
    typeNames_ = {};
    visible_ = &names_;
    stmt.function->name = copy.symbol->name;
    result.push_back(std::make_unique<Stmt>(Stmt{fn.name.loc, {}, std::move(stmt)}));
  }
  return result;
}

// --- Inference ---

// `type` with the generic's parameters replaced. A null argument is still unknown.
const Type* Checker::substitute(const Type* type, const Generic& generic, const Types& args) {
  if (!type->hasParameter) return type;
  auto all = [&](const Types& types) {
    Types result;
    for (const Type* part : types) result.push_back(substitute(part, generic, args));
    return result;
  };
  switch (type->kind) {
    case Kind::Parameter:
      for (size_t i = 0; i < args.size(); ++i) {
        if (generic.params[i] == type) return args[i] ? args[i] : types_.unknownType;
      }
      return type;
    case Kind::Array: return types_.array(substitute(type->element, generic, args));
    case Kind::Function:
      return types_.function(all(type->params), substitute(type->returnType, generic, args));
    case Kind::Struct: return structCopy(type->generic, all(type->args), type->loc);
    default: return type;
  }
}

// Compares `type` with `pattern`, which can contain the generic's parameters, and
// fills in the ones in `args` that are not known yet. False if they do not fit.
bool Checker::match(const Type* pattern, const Type* type, const Generic& generic, Types& args) {
  if (type->hasError || pattern->hasError || type->is(Kind::Unknown)) return true;
  if (!pattern->hasParameter && !type->hasUnknown) return type == pattern;
  if (pattern->is(Kind::Parameter)) {
    for (size_t i = 0; i < args.size(); ++i) {
      if (generic.params[i] != pattern) continue;
      if (type->is(Kind::Void)) return false;
      if (type->hasUnknown) return true;
      if (!args[i]) args[i] = type;
      return args[i] == type || args[i]->hasError;
    }
    return type == pattern;
  }
  if (type->kind != pattern->kind || type->generic != pattern->generic) return false;
  auto all = [&](const Types& patterns, const Types& types) {
    if (patterns.size() != types.size()) return false;
    for (size_t i = 0; i < types.size(); ++i) {
      if (!match(patterns[i], types[i], generic, args)) return false;
    }
    return true;
  };
  switch (type->kind) {
    case Kind::Array: return match(pattern->element, type->element, generic, args);
    case Kind::Struct: return all(pattern->args, type->args);
    case Kind::Function:
      return all(pattern->params, type->params) &&
             match(pattern->returnType, type->returnType, generic, args);
    default: return type == pattern;
  }
}

// The type arguments written after a name. Empty places are still to be inferred.
std::optional<Checker::Types> Checker::writtenArguments(const Generic& generic,
                                                        const syntax::Name& n, Loc loc) {
  Types args = resolve(n.typeArgs);
  if (!args.empty() && args.size() != generic.params.size()) {
    error({Code::TypeArguments, loc,
           std::format("'{}' takes {}, but got {}", generic.name,
                       count(generic.params.size(), "type argument"), args.size())});
    return std::nullopt;
  }
  args.resize(generic.params.size());
  return args;
}

// Whether an expression may only get a type from the place where it is used. Such an
// argument waits until the other ones have said what the type parameters are.
bool Checker::needsExpectedType(const syntax::Expr& e) const {
  if (const auto* lambda = std::get_if<syntax::Lambda>(&e.node)) {
    const auto& params = lambda->function->params;
    return std::ranges::any_of(params, [](const auto& param) { return !param.type; });
  }
  if (const auto* array = std::get_if<syntax::ArrayLit>(&e.node)) return array->items.empty();
  if (const auto* call = std::get_if<syntax::Call>(&e.node)) {
    const auto* name = std::get_if<syntax::Name>(&call->callee->node);
    if (!name || !name->typeArgs.empty() || !visible_->generics.contains(name->name)) return false;
    return call->args.empty() || std::ranges::any_of(call->args, [&](const auto& arg) {
             return needsExpectedType(*arg);
           });
  }
  return std::holds_alternative<syntax::NilLit>(e.node);
}

ExprPtr Checker::unclear(const Generic& generic, const Types& args, const syntax::Expr& e) {
  size_t missing = std::ranges::find(args, nullptr) - args.begin();
  std::string example = generic.name + "<";
  for (size_t i = 0; i < args.size(); ++i) {
    example += (i ? ", " : "") + (args[i] ? args[i]->name : "...");
  }
  return fail(e, {Code::UnclearType, e.loc,
                  std::format("cannot tell what '{}' is for this use of '{}'",
                              generic.params[missing]->name, generic.name),
                  std::format("write it out, as in {}>", example)});
}

ExprPtr Checker::genericCall(int number, const syntax::Call& call, const syntax::Expr& e,
                             const Type* expected) {
  const Generic& generic = generics_[number];
  const auto& name = std::get<syntax::Name>(call.callee->node);
  std::optional<Types> written = writtenArguments(generic, name, call.callee->loc);
  bool isWrong = !written;
  Types known = isWrong ? Types(generic.params.size(), types_.errorType) : *written;
  // What the surroundings expect is only a hint. The arguments have the last word.
  Types hints = known;
  if (expected && !match(generic.gives, expected, generic, hints)) hints = known;
  auto withHints = [&] {
    Types all = known;
    for (size_t i = 0; i < all.size(); ++i) {
      if (!all[i]) all[i] = hints[i];
    }
    return all;
  };

  if (call.args.size() != generic.takes.size()) {
    error({Code::WrongArgumentCount, e.loc,
           countMessage(generic.name, generic.takes.size(), false, call.args.size())});
    isWrong = true;
  }
  std::vector<ExprPtr> args(call.args.size());
  for (bool isLate : {false, true}) {
    for (size_t i = 0; i < args.size(); ++i) {
      if (needsExpectedType(*call.args[i]) != isLate) continue;
      if (i >= generic.takes.size()) {
        args[i] = infer(*call.args[i], types_.errorType);
        continue;
      }
      const Type* pattern = generic.takes[i];
      args[i] = infer(*call.args[i], substitute(pattern, generic, withHints()));
      const Type* type = args[i]->type;
      if (!match(pattern, type, generic, known)) {
        Types shown = known;  // with [T] and not [_] for what is unknown
        for (size_t j = 0; j < shown.size(); ++j) {
          if (!shown[j]) shown[j] = generic.params[j];
        }
        const Type* want = substitute(pattern, generic, shown);
        error({Code::WrongType, call.args[i]->loc,
               std::format("argument {} of '{}' must be {}, but this is {}", i + 1, generic.name,
                           want->name, type->name),
               conversionHelp(want, type)});
        isWrong = true;
      }
      isWrong |= type->hasError;
    }
  }
  if (isWrong) return makeExpr(e, types_.errorType, NilLit{});
  known = withHints();
  if (hasUnknown(known)) return unclear(generic, known, e);

  if (generic.structure) {
    const Type* type = structCopy(number, known, e.loc);
    return makeExpr(e, type, Call{Call::Target::Struct, nullptr, std::move(args)});
  }
  Symbol* copy = functionCopy(number, known, e.loc);
  if (!copy) return makeExpr(e, types_.errorType, NilLit{});
  ExprPtr callee = makeExpr(*call.callee, copy->type, Name{copy});
  return makeExpr(e, copy->type->returnType,
                  Call{Call::Target::TopLevelFunction, std::move(callee), std::move(args)});
}

// A generic function that is used as a value, such as first<int>.
ExprPtr Checker::genericValue(int number, const syntax::Name& n, const syntax::Expr& e,
                              const Type* expected) {
  const Generic& generic = generics_[number];
  std::optional<Types> args = writtenArguments(generic, n, e.loc);
  if (!args) return makeExpr(e, types_.errorType, NilLit{});
  if (expected) match(types_.function(generic.takes, generic.gives), expected, generic, *args);
  if (hasUnknown(*args)) return unclear(generic, *args, e);
  Symbol* copy = functionCopy(number, *args, e.loc);
  if (!copy) return makeExpr(e, types_.errorType, NilLit{});
  return makeExpr(e, copy->type, Name{copy});
}

}  // namespace loonie
