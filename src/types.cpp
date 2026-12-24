#include "types.h"

namespace loonie {
namespace {

void addPart(Type& whole, const Type* part) {
  whole.hasError |= part->hasError;
  whole.hasParameter |= part->hasParameter;
  whole.hasUnknown |= part->hasUnknown;
}

}  // namespace

Type* TypeTable::add(Type type) {
  types_.push_back(std::make_unique<Type>(std::move(type)));
  return types_.back().get();
}

const Type* TypeTable::array(const Type* element) {
  const Type*& found = arrays_[element];
  if (!found) {
    Type type{.kind = Type::Kind::Array, .name = "[" + element->name + "]", .element = element};
    addPart(type, element);
    found = add(std::move(type));
  }
  return found;
}

const Type* TypeTable::function(std::vector<const Type*> params, const Type* returnType) {
  std::vector<const Type*> key = params;
  key.push_back(returnType);
  const Type*& found = functions_[std::move(key)];
  if (found) return found;

  Type type{.kind = Type::Kind::Function, .name = "fn(", .returnType = returnType};
  for (size_t i = 0; i < params.size(); ++i) {
    type.name += (i ? ", " : "") + params[i]->name;
    addPart(type, params[i]);
  }
  type.name += ")";
  if (!returnType->is(Type::Kind::Void)) type.name += " -> " + returnType->name;
  addPart(type, returnType);
  type.params = std::move(params);
  return found = add(std::move(type));
}

Type* TypeTable::newStruct(std::string name, Loc loc) {
  return add({.kind = Type::Kind::Struct, .name = std::move(name), .loc = loc});
}

Type* TypeTable::newStruct(std::string name, Loc loc, int generic, std::vector<const Type*> args) {
  Type type{.kind = Type::Kind::Struct, .name = std::move(name), .loc = loc, .generic = generic};
  for (const Type* arg : args) addPart(type, arg);
  type.args = std::move(args);
  return add(std::move(type));
}

const Type* TypeTable::newParameter(std::string name) {
  return add({.kind = Type::Kind::Parameter, .name = std::move(name), .hasParameter = true});
}

}  // namespace loonie
