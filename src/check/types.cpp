// Types: what a written type means, and the copies of structs and enums.
#include <algorithm>
#include <format>
#include <functional>
#include <utility>

#include "check/checker.h"

namespace loonie {
namespace {

using Kind = Type::Kind;

// A field is an 8-bit operand in the bytecode, and an enum needs one for its variant.
constexpr size_t kMostFields = 255;
constexpr size_t kMostValues = kMostFields - 1;
constexpr size_t kMostVariants = 255;

}  // namespace

std::string withArguments(const std::string& name, const std::vector<const Type*>& args) {
  if (args.empty()) return name;
  std::string text;
  for (const Type* arg : args) text += (text.empty() ? "" : ", ") + arg->name;
  return name.empty() ? "(" + text + ")" : name + "<" + text + ">";
}

bool mentions(const Type* type, const Type* param) {
  auto isInside = [&](const Type* part) { return mentions(part, param); };
  return type == param || (type->element && isInside(type->element)) ||
         (type->returnType && isInside(type->returnType)) ||
         std::ranges::any_of(type->params, isInside) || std::ranges::any_of(type->args, isInside);
}

// The struct or enum with this name, or null if there is none.
const Checker::Declaration* Checker::typeNamed(const std::string& name,
                                               const std::string& module) const {
  const Names& names = namesIn(module);
  auto found = names.types.find(name);
  return found == names.types.end() ? nullptr : &declarations_[found->second];
}

const Type* Checker::resolve(const syntax::Type& syntax) {
  switch (syntax.kind) {
    case syntax::Type::Kind::Array: return types_.array(resolve(syntax.args[0]));
    case syntax::Type::Kind::Tuple: {
      Types items = resolve(syntax.args);
      if (std::ranges::any_of(items, &Type::hasError)) return types_.errorType;
      return typeCopy(tupleOf(items.size(), syntax.loc), items, syntax.loc);
    }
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
  const Names& names = namesIn(syntax.module);
  std::string name = syntax.module.empty() ? syntax.name : syntax.module + "." + syntax.name;
  const Type* simple = nullptr;
  for (const Type* builtin : {types_.intType, types_.floatType, types_.boolType, types_.charType,
                              types_.stringType}) {
    if (builtin->name == name) simple = builtin;
  }
  for (size_t i = 0; i < typeNames_.types.size(); ++i) {
    if (typeNames_.names[i].text != name) continue;
    simple = typeNames_.types[i];
    recordUse(syntax.loc, typeNames_.names[i].loc);
  }
  if (simple && syntax.args.empty()) return simple;

  auto found = names.types.find(syntax.name);
  if (simple || found == names.types.end()) {
    if (simple) {
      error({Code::TypeArguments, syntax.loc, std::format("'{}' takes no type arguments", name)});
      return types_.errorType;
    }
    if (names.interfaces.contains(syntax.name)) {
      error({Code::UnknownType, syntax.loc, std::format("'{}' is an interface, not a type", name),
             std::format("use a type parameter, as in fn f<T: {}>(x: T)", name)});
      return types_.errorType;
    }
    if (!syntax.module.empty()) {
      unknownInModule(syntax.loc, syntax.module, namesIn(syntax.module), syntax.name);
      return types_.errorType;
    }
    Candidates known;
    for (std::string builtin : {"int", "float", "bool", "char", "string"}) known[builtin] = kNoLoc;
    for (const syntax::TypeParam& param : typeNames_.names) known.emplace(param.text, param.loc);
    for (const auto& [typeName, number] : names.types) {
      known.emplace(typeName, declarations_[number].loc);
    }
    error({Code::UnknownType, syntax.loc, std::format("unknown type '{}'", name),
           suggestFor({syntax.loc, name}, known)});
    return types_.errorType;
  }
  const Declaration& decl = declarations_[found->second];
  recordUse(syntax.loc, decl.loc);
  Types args = resolve(syntax.args);
  if (args.size() == decl.params.size()) {
    if (!checkBounds(decl, args, syntax.loc)) return types_.errorType;
    return typeCopy(found->second, args, syntax.loc);
  }
  if (decl.params.empty()) {
    error({Code::TypeArguments, syntax.loc, std::format("'{}' takes no type arguments", name)});
  } else {
    error({Code::TypeArguments, syntax.loc,
           std::format("'{}' takes {}, but got {}", name,
                       count(decl.params.size(), "type argument"), args.size()),
           std::format("it is declared as {}", withArguments(name, decl.params))});
  }
  return types_.errorType;
}

const Type* Checker::signature(const syntax::Function& fn, const Type* self) {
  Types params;
  for (const syntax::Param& param : fn.params) {
    params.push_back(param.type ? resolve(*param.type) : self);
  }
  return types_.function(std::move(params),
                         fn.returnType ? resolve(*fn.returnType) : types_.voidType);
}

// --- Structs and enums ---

// What a call takes and gives, when the types inside are known.
void Checker::completeType(Declaration& decl, int number) {
  decl.gives = typeCopy(number, decl.params, decl.loc);
  if (decl.structure) {
    Types fields;
    for (const FieldInfo& field : decl.gives->fields) fields.push_back(field.type);
    decl.takes.push_back(std::move(fields));
  }
  for (const Variant& variant : decl.gives->variants) decl.takes.push_back(variant.payload);
}

// Whether a program can make a value of this type without having one already. `asking` has
// the types that lead to this question.
bool Checker::canExist(const Type* type, Types& asking) {
  if (contains(asking, type)) return false;
  auto all = [&](const auto& parts, auto typeOf) {
    asking.push_back(type);
    bool result = std::ranges::all_of(
        parts, [&](const auto& part) { return canExist(std::invoke(typeOf, part), asking); });
    asking.pop_back();
    return result;
  };
  if (type->is(Kind::Struct)) return all(type->fields, &FieldInfo::type);
  if (!type->is(Kind::Enum) || type->variants.empty()) return true;
  return std::ranges::any_of(type->variants, [&](const Variant& variant) {
    return all(variant.payload, std::identity{});
  });
}

// The declaration of (T0, T1), as if somebody had written struct <T0, T1> { 0: T0, 1: T1 }.
// So nothing else has to know how a tuple is made, copied, printed or matched.
int Checker::tupleOf(size_t size, Loc loc) {
  if (auto found = tuples_.find(size); found != tuples_.end()) return found->second;
  syntax::StructStmt& syntax = tupleSyntax_.emplace_back();
  syntax.name.loc = loc;
  for (size_t i = 0; i < size; ++i) {
    std::string param = std::format("T{}", i);
    syntax.typeParams.push_back({loc, param, {}});
    syntax.fields.push_back({{loc, std::to_string(i)}, syntax::Type{.loc = loc, .name = param}});
  }
  int number = newDeclaration(syntax.name, syntax.typeParams);
  tuples_[size] = number;
  Declaration& decl = declarations_[number];
  decl.structure = &syntax;
  decl.names = namesSoFar();
  completeType(decl, number);
  return number;
}

const Type* Checker::typeCopy(int number, const Types& args, Loc loc) {
  Declaration& decl = declarations_[number];
  if (auto found = decl.types.find(args); found != decl.types.end()) return found->second;
  if (!acceptsTypeArguments(decl, args, loc)) return types_.errorType;
  Type* copy = types_.declared(decl.structure ? Kind::Struct : Kind::Enum,
                               withArguments(decl.name, args), decl.loc, number, args);
  decl.types[args] = copy;  // before what is inside, which can use the type itself

  // The first copy is the declaration itself, with its own parameters as arguments.
  // Only that one reports what is wrong with the types inside.
  bool outerQuiet = std::exchange(isQuiet_, args != decl.params);
  TypeNames outerNames = std::exchange(typeNames_, TypeNames{decl.typeParams, args});
  const Names* outerVisible = std::exchange(visible_, decl.names.get());
  if (decl.structure) {
    declareFields(decl.structure->fields, *copy);
  } else {
    declareVariants(decl.enumeration->variants, *copy);
  }
  visible_ = outerVisible;
  typeNames_ = std::move(outerNames);
  isQuiet_ = outerQuiet;
  return copy;
}

void Checker::declareFields(const std::vector<syntax::Param>& fields, Type& type) {
  for (const auto& [name, typeSyntax] : fields) {
    auto other = std::ranges::find(type.fields, name.text, &FieldInfo::name);
    if (other != type.fields.end()) {
      error({Code::AlreadyDeclared, name.loc,
             std::format("field '{}' is already declared", name.text), "",
             {{other->loc, "first declared here"}}});
      continue;
    }
    if (type.fields.size() == kMostFields) {
      error({Code::ProgramTooLarge, name.loc,
             std::format("a struct can have at most {} fields", kMostFields)});
      return;
    }
    type.fields.push_back({name.text, resolve(*typeSyntax), name.loc});
  }
}

void Checker::declareVariants(const std::vector<syntax::EnumStmt::Variant>& variants, Type& type) {
  for (const auto& [name, payload] : variants) {
    auto other = std::ranges::find(type.variants, name.text, &Variant::name);
    if (other != type.variants.end()) {
      error({Code::AlreadyDeclared, name.loc,
             std::format("variant '{}' is already declared", name.text), "",
             {{other->loc, "first declared here"}}});
    }
    if (type.variants.size() == kMostVariants || payload.size() > kMostValues) {
      error({Code::ProgramTooLarge, name.loc,
             std::format("an enum can have at most {} variants with {} values each", kMostVariants,
                         kMostValues)});
      return;
    }
    type.variants.push_back({name.text, resolve(payload), name.loc});
  }
}

}  // namespace loonie
