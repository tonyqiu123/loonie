// Functions in impls: methods such as stack.push(1), and functions such as Stack.new()
// that belong to a type but take no object.
#include <algorithm>
#include <format>
#include <iterator>
#include <utility>

#include "check/checker.h"

namespace loonie {
namespace {

using Kind = Type::Kind;

// Whether some type is both an `a` and a `b`, as [int] is a [T] and a [int].
bool overlap(const Type* a, const Type* b) {
  if (a == b || a->is(Kind::Parameter) || b->is(Kind::Parameter)) return true;
  if (a->kind != b->kind || a->declaration != b->declaration) return false;
  auto all = [](const std::vector<const Type*>& x, const std::vector<const Type*>& y) {
    return std::ranges::equal(x, y, overlap);
  };
  switch (a->kind) {
    case Kind::Array: return overlap(a->element, b->element);
    case Kind::Function: return all(a->params, b->params) && overlap(a->returnType, b->returnType);
    case Kind::Struct:
    case Kind::Enum: return all(a->args, b->args);
    default: return false;
  }
}

}  // namespace

void Checker::declareMethods(const syntax::ImplStmt& impl) {
  // Each function has type parameters of its own, so the type is read again for each.
  for (const auto& fn : impl.functions) {
    std::vector<syntax::TypeParam> typeParams = impl.typeParams;
    std::ranges::copy(fn->typeParams, std::back_inserter(typeParams));
    int number = newDeclaration(fn->name, std::move(typeParams));
    Declaration& decl = declarations_[number];
    decl.function = fn.get();
    decl.selfParams = impl.typeParams.size();
    typeNames_ = {decl.typeParams, decl.params};
    decl.self = resolve(impl.type);
    bool isWrong = decl.self->hasError;
    for (size_t i = 0; i < decl.selfParams && !isWrong; ++i) {
      if (mentions(decl.self, decl.params[i])) continue;
      error({Code::WrongImpl, impl.typeParams[i].loc,
             std::format("'{}' is not part of {}", impl.typeParams[i].text, decl.self->name),
             "so a call could not tell what it is"});
      isWrong = true;
    }
    const Type* type = signature(*fn, decl.self);
    typeNames_ = {};
    decl.takes = {type->params};
    decl.gives = type->returnType;
    recordFunction(*fn, type->params, type->returnType, Declared::Kind::Method);
    if (isWrong || !canDeclareMethod(*fn, decl.self)) continue;
    declared_[fn.get()] = number;
    names_.methods[fn->name.text].push_back(number);
    namesSoFar_.reset();
  }
}

// Reports a name that this type uses already.
bool Checker::canDeclareMethod(const syntax::Function& fn, const Type* self) {
  auto field = std::ranges::find(self->fields, fn.name.text, &FieldInfo::name);
  if (field != self->fields.end()) {
    error({Code::AlreadyDeclared, fn.name.loc,
           std::format("{} already has a field '{}'", self->name, fn.name.text), "",
           {{field->loc, "declared here"}}});
    return false;
  }
  for (int number : names_.methods[fn.name.text]) {
    const Declaration& other = declarations_[number];
    // A program can have its own version of what the prelude has, and a REPL a newer one.
    if (repl_ || isPrelude(other.loc) || !overlap(other.self, self)) continue;
    error({Code::AlreadyDeclared, fn.name.loc,
           std::format("{} already has a function '{}'", self->name, fn.name.text), "",
           {{other.loc, "first declared here"}}});
    return false;
  }
  return true;
}

// The number of the method, or -1. A type parameter has the methods of its interfaces, and
// among those in impls the newest one comes first.
int Checker::methodOf(const Type* self, const std::string& name) {
  if (self->hasError) return -1;
  if (auto bounds = bounds_.find(self); bounds != bounds_.end()) {
    for (int interface : bounds->second) {
      for (int number : interfaces_[interface].functions) {
        if (declarations_[number].name == name) return number;
      }
    }
  }
  auto search = [&](const Names& names) {
    auto found = names.methods.find(name);
    if (found == names.methods.end()) return -1;
    for (auto number = found->second.rbegin(); number != found->second.rend(); ++number) {
      const Declaration& decl = declarations_[*number];
      Types args(decl.params.size());
      if (!decl.function->hasSelf || !match(decl.self, self, decl, args)) continue;
      if (fitsBounds(decl, args)) return *number;
    }
    return -1;
  };
  // A copy sees the methods that its declaration could see. A type argument can come from
  // further down or from another file, and then its methods do too.
  int found = search(*visible_);
  return found < 0 && visible_ != &names_ ? search(names_) : found;
}

// The method that an operator, a loop or an interface can use, or -1. It has no type
// parameters of its own, because there is no place to say what they are.
int Checker::plainMethodOf(const Type* self, const std::string& name) {
  int method = methodOf(self, name);
  if (method < 0) return -1;
  const Declaration& decl = declarations_[method];
  return decl.params.size() == decl.selfParams ? method : -1;
}

ExprPtr Checker::callMethod(int number, std::vector<ExprPtr> args, const syntax::Expr& e) {
  const Declaration& decl = declarations_[number];
  Types typeArgs(decl.params.size());
  match(decl.self, args[0]->type, decl, typeArgs);
  Symbol* copy = functionCopy(number, typeArgs, e.loc);
  if (!copy) return placeholder(e, types_.errorType);
  ExprPtr function = makeExpr(e, copy->type, Name{copy});
  return makeExpr(e, copy->type->returnType,
                  Call{Call::Target::TopLevelFunction, std::move(function), std::move(args)});
}

// The function in Stack.new(), if `type` is a type.
std::optional<Checker::Callee> Checker::functionOf(const syntax::Name& type,
                                                   const syntax::Ident& name) {
  const Names& names = namesIn(type.module);
  auto declared = names.types.find(type.name);
  bool isDeclared = declared != names.types.end();
  auto isOwner = [&](const Type* self) {
    if (self->declaration >= 0) return isDeclared && self->declaration == declared->second;
    return self->name == type.name && type.module.empty();
  };
  Candidates known;
  bool isMethod = false;
  for (const auto& [other, numbers] : visible_->methods) {
    for (auto number = numbers.rbegin(); number != numbers.rend(); ++number) {
      const Declaration& decl = declarations_[*number];
      if (!isOwner(decl.self)) continue;
      if (decl.function->hasSelf) {
        isMethod |= other == name.text;
        continue;
      }
      if (other == name.text) {
        recordUse(name.loc, decl.loc);
        return Callee{mayUse(name, decl.loc, type.name) ? *number : -1};
      }
      if (isVisible(other, decl.loc, name.loc)) known[other] = decl.loc;
    }
  }
  if (!isDeclared) return std::nullopt;
  if (isMethod) {
    error({Code::NotAValue, name.loc,
           std::format("'{}' is a method, so it needs an object", name.text),
           std::format("call it as value.{}(...)", name.text)});
  } else {
    error({Code::UnknownField, name.loc,
           std::format("'{}' has no function '{}'", type.name, name.text),
           suggestFor(name, known)});
  }
  return Callee{-1};
}

}  // namespace loonie
