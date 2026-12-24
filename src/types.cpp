#include "types.h"

#include <format>
#include <utility>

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

Type* TypeTable::declared(Type::Kind kind, std::string name, Loc loc, int declaration,
                          std::vector<const Type*> args) {
  Type type{.kind = kind, .name = std::move(name), .loc = loc, .declaration = declaration};
  for (const Type* arg : args) addPart(type, arg);
  type.args = std::move(args);
  return add(std::move(type));
}

const Type* TypeTable::newParameter(std::string name) {
  return add({.kind = Type::Kind::Parameter, .name = std::move(name), .hasParameter = true});
}

// --- How values are stored ---

void TypeTable::finish() {
  size_t first = finished_;
  for (size_t i = first; i < types_.size(); ++i) {
    if (types_[i]->is(Type::Kind::Enum)) types_[i]->form = formOf(*types_[i]);
  }
  // The new layouts go to the end of the list, where the last loop finds them.
  for (size_t i = first; i < types_.size(); ++i) {
    Type& type = *types_[i];
    if (!type.is(Type::Kind::Enum) || type.form != EnumForm::Object) continue;
    int64_t number = 0;
    for (Variant& variant : type.variants) {
      Type layout{.kind = Type::Kind::Struct, .name = variant.name, .loc = variant.loc};
      layout.fields.push_back({std::format("variant {}", number++), intType});
      for (const Type* part : variant.payload) layout.fields.push_back({"", part});
      variant.layout = add(std::move(layout));
    }
  }
  for (size_t i = first; i < types_.size(); ++i) {
    Type& type = *types_[i];
    for (size_t field = 0; field < type.fields.size(); ++field) {
      if (type.fields[field].type->isRef()) type.refFields.push_back(static_cast<uint8_t>(field));
    }
  }
  finished_ = types_.size();
}

// Each form is decided once and then kept. Two enums that contain each other could
// otherwise both use null, and nobody could tell those nulls apart.
EnumForm TypeTable::formOf(const Type& type) {
  if (auto found = forms_.find(&type); found != forms_.end()) return found->second;
  forms_[&type] = EnumForm::Nullable;  // the safe answer while this one is being decided
  return forms_[&type] = decideForm(type);
}

EnumForm TypeTable::decideForm(const Type& type) {
  size_t values = 0;
  for (const Variant& variant : type.variants) values += variant.payload.size();
  if (values == 0) return EnumForm::Index;
  if (values > 1 || type.variants.size() != 2) return EnumForm::Object;
  const Type* payload = type.variants[type.variants[0].payload.empty()].payload[0];
  return isNeverNull(payload) ? EnumForm::Nullable : EnumForm::Object;
}

bool TypeTable::isNeverNull(const Type* type) {
  switch (type->kind) {
    case Type::Kind::String:
    case Type::Kind::Array:
    case Type::Kind::Function:
    case Type::Kind::Struct: return true;
    case Type::Kind::Enum: return formOf(*type) == EnumForm::Object;
    default: return false;
  }
}

}  // namespace loonie
