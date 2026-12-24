// Static types. Each distinct type exists once, so two types are equal exactly
// when their pointers are equal.
#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include "source.h"

namespace loonie {

struct Type;

struct FieldInfo {
  std::string name;
  const Type* type;
  Loc loc = {};  // where it is declared
};

// One case of an enum.
struct Variant {
  std::string name;
  std::vector<const Type*> payload;
  Loc loc = {};
  // A struct with the number of the variant and then the payload. See EnumForm::Object.
  const Type* layout = nullptr;
};

// How the values of an enum are stored.
enum class EnumForm {
  Index,     // no variant has a payload: the number of the variant
  Nullable,  // like an Option of a string: null, or else the payload itself
  Object,    // a reference to a struct, see Variant::layout
};

// How an array stores its items.
enum class ItemKind : uint8_t {
  Word,  // 8 bytes
  Ref,   // 8 bytes, which the collector has to follow
  Byte,  // 1 byte, for bool and char
};

struct Type {
  // The first three never leave the checker. Error is the type of an expression that
  // has already been reported. It fits everywhere, so one mistake gives one error.
  // Parameter is the T of a generic declaration. Unknown is a part of an expected type
  // that is still to be inferred.
  enum class Kind {
    Error, Parameter, Unknown, Void, Int, Float, Bool, Char, String, Array, Function, Struct, Enum
  };

  Kind kind;
  std::string name;  // as written in source: "[int]", "Pair<int, bool>", "(int, string)"
  const Type* element = nullptr;      // Array
  std::vector<const Type*> params;    // Function
  const Type* returnType = nullptr;   // Function
  std::vector<FieldInfo> fields;      // Struct
  std::vector<uint8_t> refFields;     // Struct: which fields the collector must follow
  std::vector<Variant> variants = {};  // Enum
  EnumForm form = EnumForm::Object;    // Enum
  // Struct and Enum: where it is declared, the number of the declaration in the checker,
  // and the type arguments of this copy of it.
  Loc loc = {};
  int declaration = -1;
  std::vector<const Type*> args = {};

  // Whether this type or a part of it is one of the first three kinds.
  bool hasError = false;
  bool hasParameter = false;
  bool hasUnknown = false;

  bool is(Kind k) const { return kind == k; }
  bool isNumber() const { return kind == Kind::Int || kind == Kind::Float; }
  // (int, string) is a struct with the fields 0 and 1, which nobody has to declare.
  bool isTuple() const { return kind == Kind::Struct && name.starts_with('('); }
  // Map and Set of std/prelude/maps.loonie, which print their entries and not their fields.
  bool isMap() const {
    return fields.size() == 5 && fields[0].name == "_keys" && fields[2].name == "_hashes";
  }
  bool isSet() const { return fields.size() == 1 && fields[0].type->isMap(); }
  // Pair for Pair<int, bool>, and nothing for a tuple
  std::string shortName() const { return isTuple() ? "" : name.substr(0, name.find('<')); }

  // True when values of this type are pointers to heap objects. Values carry no
  // tags at run time, so this is how the garbage collector finds the pointers.
  // The answer for an enum is right only after TypeTable::finish().
  bool isRef() const {
    return kind >= Kind::String && !(kind == Kind::Enum && form == EnumForm::Index);
  }

  // Struct: fills refFields, once it is known how the types of the fields are stored.
  void findRefFields();

  // For an array of values of this type.
  ItemKind itemKind() const {
    if (kind == Kind::Bool || kind == Kind::Char) return ItemKind::Byte;
    return isRef() ? ItemKind::Ref : ItemKind::Word;
  }
};

class TypeTable {
  // First, because the initializers below already add to it.
  std::vector<std::unique_ptr<Type>> types_;

 public:
  const Type* const errorType = add({.kind = Type::Kind::Error, .name = "?", .hasError = true});
  const Type* const unknownType =
      add({.kind = Type::Kind::Unknown, .name = "_", .hasUnknown = true});
  const Type* const voidType = add({.kind = Type::Kind::Void, .name = "void"});
  const Type* const intType = add({.kind = Type::Kind::Int, .name = "int"});
  const Type* const floatType = add({.kind = Type::Kind::Float, .name = "float"});
  const Type* const boolType = add({.kind = Type::Kind::Bool, .name = "bool"});
  const Type* const charType = add({.kind = Type::Kind::Char, .name = "char"});
  const Type* const stringType = add({.kind = Type::Kind::String, .name = "string"});

  const Type* array(const Type* element);
  const Type* function(std::vector<const Type*> params, const Type* returnType);

  // Structs and enums are equal by declaration, not by shape, so this always adds a new
  // type. The caller fills in the fields or variants once all the names are known.
  Type* declared(Type::Kind kind, std::string name, Loc loc, int declaration,
                 std::vector<const Type*> args);
  // Decides how the new types are stored. That has to wait until every field and
  // variant is known, because types can contain each other.
  void finish();
  // Each type parameter is a type of its own, even if another one has the same name.
  const Type* newParameter(std::string name);

 private:
  Type* add(Type type);
  EnumForm formOf(const Type& type);
  EnumForm decideForm(const Type& type);
  bool isNeverNull(const Type* type);

  size_t finished_ = 0;  // how many of types_ finish() has seen
  std::unordered_map<const Type*, EnumForm> forms_;

  std::unordered_map<const Type*, const Type*> arrays_;  // by element
  std::map<std::vector<const Type*>, const Type*> functions_;  // by parameters and result
};

}  // namespace loonie
