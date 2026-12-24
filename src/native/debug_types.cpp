#include "native/debug_types.h"

#include <algorithm>
#include <cctype>

#include "native/layout.h"

namespace loonie::native {

using namespace layout;
using Kind = Type::Kind;

std::string TypeWriter::labelOf(const Type* type) {
  if (type->kind < Kind::String) return out_.local("number", static_cast<int>(type->kind));
  // An Option of a string, for example, is null or that string.
  if (type->is(Kind::Enum) && type->form == EnumForm::Nullable) {
    return labelOf(type->variants[type->variants[0].payload.empty()].payload[0]);
  }
  auto found = std::ranges::find(types_, type);
  int number = static_cast<int>(found - types_.begin());
  if (found == types_.end()) types_.push_back(type);
  return out_.local("type", number);
}

void TypeWriter::write() {
  number(Kind::Int, "int", dwarf::Signed, 8);
  number(Kind::Float, "float", dwarf::FloatNumber, 8);
  // One byte in an array, and eight elsewhere. The lowest comes first, so this fits both.
  number(Kind::Bool, "bool", dwarf::Boolean, 1);
  number(Kind::Char, "char", dwarf::Character, 1);
  // The list grows on the way.
  for (size_t i = 0; i < types_.size(); ++i) {
    const Type& type = *types_[i];
    int number = static_cast<int>(i);
    out_.label(out_.local("type", number));
    if (type.is(Kind::Enum) && type.form == EnumForm::Index) {
      enumeration(type);
    } else if (type.is(Kind::Function)) {
      out_.entry(dwarf::AnyPointerType);
      out_.number(kWord);
    } else {
      std::string name = out_.local("object", number);
      pointerTo(name);
      type.is(Kind::Enum) ? variants(type, name) : object(type, name);
    }
  }
}

void TypeWriter::number(Kind kind, const char* name, dwarf::Encoding encoding, int bytes) {
  out_.label(out_.local("number", static_cast<int>(kind)));
  out_.entry(dwarf::NumberType);
  out_.text(name);
  out_.byte(encoding);
  out_.number(bytes);
}

void TypeWriter::enumeration(const Type& type) {
  out_.entry(dwarf::EnumType);
  out_.text(type.name);
  out_.number(kWord);
  for (size_t i = 0; i < type.variants.size(); ++i) {
    out_.entry(dwarf::Enumerator);
    out_.text(type.variants[i].name);
    out_.number(i);
  }
  out_.end();
}

void TypeWriter::object(const Type& type, const std::string& name) {
  if (type.is(Kind::Struct)) {
    out_.label(name);
    structure(type.name, 2 + type.fields.size());
    int64_t offset = kStructFields;
    for (const FieldInfo& field : type.fields) {
      member(field.name, labelOf(field.type), offset);
      offset += kWord;
    }
    return out_.end();
  }
  bool isText = type.is(Kind::String);
  std::string items = name + "_items";
  out_.label(items);
  pointerTo(isText ? out_.local("number", static_cast<int>(Kind::Char)) : labelOf(type.element));
  out_.label(name);
  structure(type.name, 4);
  member("length", out_.local("number", static_cast<int>(Kind::Int)),
         isText ? kStringLength : kArraySize);
  member(isText ? "text" : "items", items, isText ? kStringData : kArrayItems);
  out_.end();
}

// The number of the variant, and behind it the contents of every variant at the same place.
// Only those of the right one mean something.
void TypeWriter::variants(const Type& type, const std::string& name) {
  out_.label(name + "_variant");
  enumeration(type);
  size_t most = 0;
  for (size_t i = 0; i < type.variants.size(); ++i) {
    const Variant& variant = type.variants[i];
    if (variant.payload.empty()) continue;
    most = std::max(most, variant.payload.size());
    out_.label(name + "_" + std::to_string(i));
    structure(type.name + "." + variant.name, variant.payload.size());
    for (size_t part = 0; part < variant.payload.size(); ++part) {
      member(std::to_string(part), labelOf(variant.payload[part]), kWord * part);
    }
    out_.end();
  }
  out_.label(name);
  structure(type.name, 3 + most);
  member("variant", name + "_variant", kStructFields);
  for (size_t i = 0; i < type.variants.size(); ++i) {
    if (type.variants[i].payload.empty()) continue;
    member(type.variants[i].name, name + "_" + std::to_string(i), kStructFields + kWord);
  }
  out_.end();
}

void TypeWriter::pointerTo(const std::string& label) {
  out_.entry(dwarf::PointerType);
  out_.number(kWord);
  out_.reference(label);
}

void TypeWriter::structure(const std::string& name, int64_t words) {
  out_.entry(dwarf::StructType);
  out_.text(name);
  out_.number(kWord * words);
}

void TypeWriter::member(const std::string& name, const std::string& type, int64_t offset) {
  out_.entry(dwarf::Member);
  // In C, `pair.0` means nothing.
  out_.text(std::isdigit(static_cast<unsigned char>(name[0])) ? "_" + name : name);
  out_.reference(type);
  out_.number(offset);
}

}  // namespace loonie::native
