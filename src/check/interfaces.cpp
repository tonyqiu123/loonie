// Interfaces: lists of methods that a type parameter can ask for, as in <T: Ordered>.
// A type fits if it has the methods. It does not have to say so.
#include <algorithm>
#include <format>
#include <utility>

#include "check/checker.h"

namespace loonie {

// The names first, because type parameters use them, and structs have type parameters.
void Checker::declareInterfaces(const syntax::Block& program) {
  for (const auto& stmt : program) {
    const auto* decl = std::get_if<syntax::InterfaceStmt>(&stmt->node);
    if (!decl) continue;
    const auto& [loc, name] = decl->name;
    auto other = names_.interfaces.find(name);
    if (other != names_.interfaces.end() && !repl_ &&
        !canReplace(interfaces_[other->second].loc)) {
      error({Code::AlreadyDeclared, loc,
             std::format("interface '{}' is already declared", name), "",
             {{interfaces_[other->second].loc, "first declared here"}}});
      continue;
    }
    record(Declared::Kind::Interface, decl->name, "interface " + name);
    names_.interfaces[name] = static_cast<int>(interfaces_.size());
    interfaces_.push_back({name, loc, decl, {}});
  }
  namesSoFar_.reset();
}

// Every function gets a declaration with one type parameter, Self. It has no body, so
// nobody ever asks for a copy: inside of a copy, the type is known and has its own method.
void Checker::declareInterfaceFunctions() {
  for (Interface& interface : interfaces_) {
    if (!interface.functions.empty()) continue;  // from an earlier program
    for (const auto& fn : interface.syntax->functions) {
      int number = newDeclaration(fn->name, {{kNoLoc, "Self", {}}});
      Declaration& decl = declarations_[number];
      decl.function = fn.get();
      decl.self = decl.params[0];
      decl.selfParams = 1;
      typeNames_ = {decl.typeParams, decl.params};
      const Type* type = signature(*fn, decl.self);
      typeNames_ = {};
      decl.takes = {type->params};
      decl.gives = type->returnType;
      recordFunction(*fn, type->params, type->returnType, Declared::Kind::Method);
      interface.functions.push_back(number);
    }
  }
}

void Checker::declareBounds(const syntax::TypeParam& param, const Type* type) {
  for (const auto& [loc, module, name] : param.bounds) {
    const Names& names = namesIn(module);
    auto found = names.interfaces.find(name);
    if (found != names.interfaces.end()) {
      recordUse(loc, interfaces_[found->second].loc);
      bounds_[type].push_back(found->second);
      continue;
    }
    if (!module.empty()) {
      unknownInModule(loc, module, name);
      continue;
    }
    Candidates known;
    for (const auto& [other, number] : names.interfaces) known[other] = interfaces_[number].loc;
    error({Code::UnknownType, loc, std::format("unknown interface '{}'", name),
           suggestFor({loc, name}, known)});
  }
}

// The function type that a method has for this object. A type parameter of its own stays
// unknown, so that such a method never equals one of an interface.
const Type* Checker::signatureFor(int method, const Type* self) {
  const Declaration& decl = declarations_[method];
  Types args(decl.params.size());
  match(decl.self, self, decl, args);
  Types takes;
  for (const Type* type : decl.takes[0]) takes.push_back(substitute(type, decl, args));
  return types_.function(std::move(takes), substitute(decl.gives, decl, args));
}

// PlainEnum in the prelude has no functions to look for. An enum fits it, or does not.
bool Checker::isPlainEnumInterface(const Interface& interface) const {
  return interface.loc.file == preludeFile_ && interface.name == "PlainEnum";
}

// An enum whose variants have no values inside, or a type parameter for one.
bool Checker::isPlainEnum(const Type* type) const {
  if (type->is(Type::Kind::Enum)) {
    return std::ranges::all_of(type->variants, &std::vector<const Type*>::empty,
                               &Variant::payload);
  }
  auto bounds = bounds_.find(type);
  return bounds != bounds_.end() && std::ranges::any_of(bounds->second, [&](int number) {
           return isPlainEnumInterface(interfaces_[number]);
         });
}

// The first function of the interface that the type does not have, or -1.
int Checker::missingFor(const Type* type, const Interface& interface) {
  for (int wanted : interface.functions) {
    int method = methodOf(type, declarations_[wanted].name);
    if (method < 0 || signatureFor(method, type) != signatureFor(wanted, type)) return wanted;
  }
  return -1;
}

bool Checker::fitsInterface(const Type* type, int interface) {
  if (isPlainEnumInterface(interfaces_[interface])) return isPlainEnum(type);
  // With impl<T: Equal> T { fn equals(...) }, a type would fit because it fits.
  auto [question, isNew] = asking_.insert({type, interface});
  if (!isNew) return false;
  bool answer = missingFor(type, interfaces_[interface]) < 0;
  asking_.erase({type, interface});
  return answer;
}

bool Checker::fitsBounds(const Declaration& decl, const Types& args) {
  for (size_t i = 0; i < args.size(); ++i) {
    auto found = bounds_.find(decl.params[i]);
    if (!args[i] || args[i]->hasError || found == bounds_.end()) continue;
    auto fitsArg = [&](int number) { return fitsInterface(args[i], number); };
    if (!std::ranges::all_of(found->second, fitsArg)) return false;
  }
  return true;
}

std::string Checker::whyNot(const Type* type, const Interface& interface) {
  if (isPlainEnumInterface(interface)) return "only enums without values inside do";
  int missing = missingFor(type, interface);
  const Type* wanted = signatureFor(missing, type);
  std::string text = std::format("it has no fn {}(self", declarations_[missing].name);
  for (size_t i = 1; i < wanted->params.size(); ++i) text += ", " + wanted->params[i]->name;
  text += ")";
  if (!wanted->returnType->is(Type::Kind::Void)) text += " -> " + wanted->returnType->name;
  return text;
}

bool Checker::checkBounds(const Declaration& decl, const Types& args, Loc loc) {
  for (size_t i = 0; i < args.size(); ++i) {
    auto found = bounds_.find(decl.params[i]);
    if (args[i]->hasError || found == bounds_.end()) continue;
    for (int number : found->second) {
      if (fitsInterface(args[i], number)) continue;
      Diagnostic diagnostic{Code::DoesNotFit, loc,
                            std::format("{} does not fit {}, which '{}' needs", args[i]->name,
                                        interfaces_[number].name, decl.name),
                            whyNot(args[i], interfaces_[number])};
      const Loc& declared = interfaces_[number].loc;
      if (declared.file != preludeFile_) diagnostic.labels = {{declared, "declared here"}};
      error(std::move(diagnostic));
      return false;
    }
  }
  return true;
}

}  // namespace loonie
