#include "types.h"

namespace loonie {

Type* TypeTable::add(Type type) {
  types_.push_back(std::make_unique<Type>(std::move(type)));
  return types_.back().get();
}

const Type* TypeTable::array(const Type* element) {
  for (const auto& type : types_) {
    if (type->is(Type::Kind::Array) && type->element == element) return type.get();
  }
  return add({.kind = Type::Kind::Array,
              .name = "[" + element->name + "]",
              .element = element,
              .hasError = element->hasError});
}

const Type* TypeTable::function(std::vector<const Type*> params, const Type* returnType) {
  for (const auto& type : types_) {
    if (type->is(Type::Kind::Function) && type->params == params &&
        type->returnType == returnType) {
      return type.get();
    }
  }
  std::string name = "fn(";
  bool hasError = returnType->hasError;
  for (size_t i = 0; i < params.size(); ++i) {
    name += (i ? ", " : "") + params[i]->name;
    hasError |= params[i]->hasError;
  }
  name += ")";
  if (!returnType->is(Type::Kind::Void)) name += " -> " + returnType->name;
  return add({.kind = Type::Kind::Function,
              .name = std::move(name),
              .params = std::move(params),
              .returnType = returnType,
              .hasError = hasError});
}

Type* TypeTable::newStruct(std::string name, Loc loc) {
  return add({.kind = Type::Kind::Struct, .name = std::move(name), .loc = loc});
}

}  // namespace loonie
