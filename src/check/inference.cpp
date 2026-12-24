// Calls of generic functions, structs and variants, and how they find out which copy
// they need.
#include <algorithm>
#include <format>
#include <utility>

#include "check/checker.h"

namespace loonie {
namespace {

using Kind = Type::Kind;

// What a name stands for after an error about it has been reported.
constexpr Checker::Callee kReported{-1};

// The Name with the type arguments in f<int> or Option<int>.None, or null.
const syntax::Name* nameWithArguments(const syntax::Expr& e) {
  if (const auto* field = std::get_if<syntax::Field>(&e.node)) {
    return std::get_if<syntax::Name>(&field->object->node);
  }
  return std::get_if<syntax::Name>(&e.node);
}

// `known`, with the values of `others` in the empty places.
std::vector<const Type*> combined(std::vector<const Type*> known,
                                  const std::vector<const Type*>& others) {
  for (size_t i = 0; i < known.size(); ++i) {
    if (!known[i]) known[i] = others[i];
  }
  return known;
}

}  // namespace

const std::string& Checker::nameOf(Callee callee) const {
  const Declaration& decl = declarations_[callee.declaration];
  return decl.enumeration ? decl.enumeration->variants[callee.variant].name.text : decl.name;
}

// The declaration that `e` names, if it does. The expected type helps to pick one of
// several variants with the same name.
std::optional<Checker::Callee> Checker::calleeOf(const syntax::Expr& e, const Type* expected) {
  const auto* name = nameWithArguments(e);
  if (!name) return std::nullopt;
  const Names& names = namesIn(name->module);
  const Symbol* symbol = lookup(*name);
  auto type = names.types.find(name->name);
  if (const auto* field = std::get_if<syntax::Field>(&e.node)) {
    if (symbol) return std::nullopt;  // a field or a method of a value
    if (type != names.types.end()) {
      recordUse(field->object->loc, declarations_[type->second].loc);
    }
    bool isEnum = type != names.types.end() && declarations_[type->second].enumeration;
    if (isEnum && syntax::startsWithCapital(field->name.text)) {
      return variantOf(type->second, field->name);
    }
    return functionOf(*name, field->name);
  }
  if (symbol) {
    if (symbol->kind != Symbol::Kind::Generic) return std::nullopt;
    recordUse(e.loc, symbol->loc);
    return Callee{names.functions.at(name->name)};
  }
  if (type == names.types.end()) {
    std::optional<Callee> variant = variantNamed(e, *name, expected);
    if (variant) recordUse(e.loc, *variant);
    return variant;
  }
  if (declarations_[type->second].enumeration) return std::nullopt;
  recordUse(e.loc, Callee{type->second});
  return Callee{type->second};
}

// The variant in Shape.Circle.
std::optional<Checker::Callee> Checker::variantOf(int number, const syntax::Ident& name) {
  const Declaration& decl = declarations_[number];
  const auto& variants = decl.enumeration->variants;
  Candidates known;
  for (size_t i = 0; i < variants.size(); ++i) {
    if (variants[i].name.text == name.text) {
      recordUse(name.loc, variants[i].name.loc);
      return Callee{number, static_cast<int>(i)};
    }
    known[variants[i].name.text] = variants[i].name.loc;
  }
  error({Code::UnknownVariant, name.loc,
         std::format("enum '{}' has no variant '{}'", decl.name, name.text),
         suggestFor(name, known)});
  return kReported;
}

// A variant without its enum, as in Circle(2.0).
std::optional<Checker::Callee> Checker::variantNamed(const syntax::Expr& e,
                                                     const syntax::Name& written,
                                                     const Type* expected) {
  const std::string& name = written.name;
  if (expected && expected->is(Kind::Enum) && written.module.empty()) {
    auto variant = std::ranges::find(expected->variants, name, &Variant::name);
    if (variant != expected->variants.end()) {
      return Callee{expected->declaration,
                    static_cast<int>(variant - expected->variants.begin())};
    }
  }
  const Names& names = namesIn(written.module);
  auto found = names.variants.find(name);
  if (found == names.variants.end()) return std::nullopt;
  std::vector<Callee> candidates;
  for (Callee candidate : found->second) {
    // In a REPL, a newer type can have taken the name of the enum.
    auto newest = names.types.find(declarations_[candidate.declaration].name);
    if (newest != names.types.end() && newest->second != candidate.declaration) continue;
    candidates.push_back(candidate);
  }
  // The variants of the program go before those of the prelude.
  if (candidates.size() > 1) {
    std::erase_if(candidates, [&](Callee callee) {
      return isPrelude(declarations_[callee.declaration].loc);
    });
  }
  if (candidates.empty()) return std::nullopt;
  if (candidates.size() == 1) return candidates[0];
  const std::string& first = declarations_[candidates[0].declaration].name;
  const std::string& second = declarations_[candidates[1].declaration].name;
  error({Code::AmbiguousVariant, e.loc,
         std::format("both '{}' and '{}' have a variant '{}'", first, second, name),
         std::format("write {}.{} or {}.{}", first, name, second, name)});
  return kReported;
}

// Whether an expression may only get a type from the place where it is used. Such an
// argument waits until the other ones have said what the type parameters are.
bool Checker::needsExpectedType(const syntax::Expr& e) {
  if (const auto* lambda = std::get_if<syntax::Lambda>(&e.node)) {
    const auto& params = lambda->function->params;
    return std::ranges::any_of(params, [](const auto& param) { return !param.type; });
  }
  if (const auto* array = std::get_if<syntax::ArrayLit>(&e.node)) return array->items.empty();

  if (const auto* tuple = std::get_if<syntax::TupleLit>(&e.node)) {
    return std::ranges::any_of(tuple->items,
                               [&](const auto& item) { return needsExpectedType(*item); });
  }

  const auto* call = std::get_if<syntax::Call>(&e.node);
  const syntax::Expr& named = call ? *call->callee : e;
  const auto* name = nameWithArguments(named);
  if (!name || !name->typeArgs.empty()) return false;
  bool outerQuiet = std::exchange(isQuiet_, true);
  std::optional<Callee> callee = calleeOf(named, nullptr);
  isQuiet_ = outerQuiet;
  if (!callee || callee->declaration < 0) return false;
  const Declaration& decl = declarations_[callee->declaration];
  if (decl.function && !call) return true;
  const Types& takes = decl.takes[callee->variant];
  for (const Type* param : decl.params) {
    if (std::ranges::none_of(takes, [&](const Type* type) { return mentions(type, param); })) {
      return true;
    }
  }
  return call && !decl.params.empty() &&
         std::ranges::any_of(call->args, [&](const auto& arg) { return needsExpectedType(*arg); });
}

// The type arguments written after a name. Empty places are still to be inferred.
std::optional<Checker::Types> Checker::writtenArguments(const Declaration& decl,
                                                        const syntax::Expr& e) {
  const auto* named = nameWithArguments(e);
  if (!named || named->typeArgs.empty()) return Types(decl.params.size());
  const syntax::Name& name = *named;
  if (decl.self) {  // Stack<int>.new() says what the type is, and that says what T is
    const Type* owner = resolveNamed({.loc = e.loc, .name = name.name, .module = name.module,
                                      .args = name.typeArgs});
    if (owner->hasError) return std::nullopt;
    Types args(decl.params.size());
    match(decl.self, owner, decl, args);
    return args;
  }
  Types args = resolve(name.typeArgs);
  if (!args.empty() && args.size() != decl.params.size()) {
    std::string takes = "no type arguments";
    if (!decl.params.empty()) {
      takes = std::format("{}, but got {}", count(decl.params.size(), "type argument"),
                          args.size());
    }
    error({Code::TypeArguments, e.loc, std::format("'{}' takes {}", name.name, takes)});
    return std::nullopt;
  }
  args.resize(decl.params.size());
  return args;
}

ExprPtr Checker::unclear(Callee callee, const Types& args, const syntax::Expr& e) {
  const Declaration& decl = declarations_[callee.declaration];
  size_t missing = std::ranges::find(args, nullptr) - args.begin();
  if (decl.isTuple()) {
    return fail(e, {Code::UnclearType, e.loc,
                    std::format("cannot tell the type of item {} of this tuple", missing),
                    "write it where the tuple goes, as in let pair: (int, string?) = ...;"});
  }
  std::string what = std::format("cannot tell what '{}' is for this use of '{}'",
                                 decl.params[missing]->name, nameOf(callee));
  if (decl.self) {
    bool isInType = missing < decl.selfParams && decl.self->declaration >= 0;
    return fail(e, {Code::UnclearType, e.loc, what,
                    isInType ? std::format("write it out, as in {}<...>.{}(...)",
                                           declarations_[decl.self->declaration].name, decl.name)
                             : "give the variable for the result a type"});
  }
  std::string example;
  for (const Type* arg : args) example += (example.empty() ? "" : ", ") + (arg ? arg->name : "...");
  example = std::format("{}<{}>", decl.name, example);
  if (decl.enumeration) example += "." + nameOf(callee);
  return fail(e, {Code::UnclearType, e.loc, what, std::format("write it out, as in {}", example)});
}

bool Checker::checkArguments(Callee callee, const std::vector<syntax::ExprPtr>& argSyntax,
                             const Types& hints, Types& known, std::vector<ExprPtr>& args) {
  const Declaration& decl = declarations_[callee.declaration];
  const Types& takes = decl.takes[callee.variant];
  size_t first = args.size();
  if (first > 0) match(takes[0], args[0]->type, decl, known);
  bool isWrong = false;
  args.resize(first + argSyntax.size());
  std::vector<bool> waits;
  for (const auto& arg : argSyntax) waits.push_back(needsExpectedType(*arg));
  for (bool isLate : {false, true}) {
    for (size_t i = 0; i < argSyntax.size(); ++i) {
      if (waits[i] != isLate) continue;
      const syntax::Expr& source = *argSyntax[i];
      if (first + i >= takes.size()) {
        args[first + i] = infer(source, types_.errorType);
        continue;
      }
      const Type* take = takes[first + i];
      args[first + i] = infer(source, substitute(take, decl, combined(known, hints)));
      const Type* type = args[first + i]->type;
      isWrong |= type->hasError;
      if (match(take, type, decl, known)) continue;
      // With [T] and not [_] for what is unknown.
      const Type* want = substitute(take, decl, combined(known, decl.params));
      std::string which = std::format("argument {} of '{}'", i + 1, nameOf(callee));
      if (decl.isTuple()) which = std::format("item {} of the tuple", i);
      error({Code::WrongType, source.loc,
             std::format("{} must be {}, but this is {}", which, want->name, type->name),
             conversionHelp(want, type)});
      isWrong = true;
    }
  }
  return !isWrong;
}

// `name` is the expression that names the callee, and `e` is the whole call. `self` is the
// object of a method call.
ExprPtr Checker::callOf(Callee callee, const syntax::Expr& name,
                        const std::vector<syntax::ExprPtr>& argSyntax, const syntax::Expr& e,
                        const Type* expected, ExprPtr self) {
  if (callee.declaration < 0) {
    for (const auto& arg : argSyntax) infer(*arg, types_.errorType);
    return placeholder(e, types_.errorType);
  }
  const Declaration& decl = declarations_[callee.declaration];
  size_t takes = decl.takes[callee.variant].size() - (self ? 1 : 0);
  bool isWrong = false;
  if (!mayUseFields(decl, e.loc, false)) {
    isWrong = true;
  } else if (decl.enumeration && takes == 0 && std::holds_alternative<syntax::Call>(e.node)) {
    error({Code::WrongArgumentCount, e.loc,
           std::format("'{}' has no values inside", nameOf(callee)),
           std::format("write {} without parentheses", nameOf(callee))});
    isWrong = true;
  } else if (argSyntax.size() != takes) {
    error({Code::WrongArgumentCount, e.loc,
           countMessage(nameOf(callee), takes, false, argSyntax.size())});
    isWrong = true;
  }
  std::optional<Types> written;
  if (self) {
    written = Types(decl.params.size());
  } else {
    written = writtenArguments(decl, name);
  }
  isWrong |= !written;
  Types known = written ? *written : Types(decl.params.size(), types_.errorType);
  // What the surroundings expect is only a hint. The arguments have the last word.
  Types hints = known;
  if (expected && !match(decl.gives, expected, decl, hints, true)) hints = known;
  if (expected && expected->hasError) {
    hints = combined(known, Types(known.size(), types_.errorType));
  }
  std::vector<ExprPtr> args;
  if (self) args.push_back(std::move(self));
  isWrong |= !checkArguments(callee, argSyntax, hints, known, args);
  if (isWrong) {
    const Type* type = decl.params.empty() ? decl.gives : types_.errorType;
    return placeholder(e, type);
  }
  for (const Type*& hint : hints) {
    if (hint && hint->hasUnknown) hint = nullptr;
  }
  known = combined(known, hints);
  if (contains(known, nullptr)) return unclear(callee, known, e);
  if (!checkBounds(decl, known, name.loc)) return placeholder(e, types_.errorType);

  if (decl.function) {
    Symbol* copy = functionCopy(callee.declaration, known, e.loc);
    if (!copy) return placeholder(e, types_.errorType);
    ExprPtr function = makeExpr(name, copy->type, Name{copy});
    return makeExpr(e, copy->type->returnType,
                    Call{Call::Target::TopLevelFunction, std::move(function), std::move(args)});
  }
  const Type* type = typeCopy(callee.declaration, known, e.loc);
  if (decl.enumeration) return makeExpr(e, type, EnumLit{callee.variant, std::move(args)});
  return makeExpr(e, type, Call{Call::Target::Struct, nullptr, std::move(args)});
}

// The callee without a call: a variant such as None, or a function such as first<int>.
ExprPtr Checker::valueOf(Callee callee, const syntax::Expr& e, const Type* expected) {
  if (callee.declaration < 0) return placeholder(e, types_.errorType);
  const Declaration& decl = declarations_[callee.declaration];
  const Types& takes = decl.takes[callee.variant];
  if (decl.structure) return undefined(e, std::get<syntax::Name>(e.node));
  if (decl.enumeration) {
    if (takes.empty()) return callOf(callee, e, {}, e, expected);
    return fail(e, {Code::NotAValue, e.loc,
                    std::format("'{}' is not complete without its {}", nameOf(callee),
                                takes.size() == 1 ? "value" : "values"),
                    std::format("write {}(...)", nameOf(callee))});
  }
  std::optional<Types> args = writtenArguments(decl, e);
  if (!args) return placeholder(e, types_.errorType);
  if (expected) match(types_.function(takes, decl.gives), expected, decl, *args);
  if (contains(*args, nullptr)) return unclear(callee, *args, e);
  if (!checkBounds(decl, *args, e.loc)) return placeholder(e, types_.errorType);
  Symbol* copy = functionCopy(callee.declaration, *args, e.loc);
  if (!copy) return placeholder(e, types_.errorType);
  return makeExpr(e, copy->type, Name{copy});
}

}  // namespace loonie
