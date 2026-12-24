// Static types. Each distinct type exists once, so two types are equal exactly
// when their pointers are equal.
#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace loonie {

struct Type;

struct FieldInfo {
  std::string name;
  const Type* type;
};

struct Type {
  enum class Kind { Void, Int, Float, Bool, String, Array, Function, Struct };

  Kind kind;
  std::string name;                   // as written in source: "[int]", "fn(int) -> bool"
  const Type* element = nullptr;      // Array
  std::vector<const Type*> params;    // Function
  const Type* returnType = nullptr;   // Function
  std::vector<FieldInfo> fields;      // Struct
  std::vector<uint8_t> refFields;     // Struct: which fields the collector must follow

  bool is(Kind k) const { return kind == k; }
  bool isNumber() const { return kind == Kind::Int || kind == Kind::Float; }

  // True when values of this type are pointers to heap objects. Values carry no
  // tags at run time, so this is how the garbage collector finds the pointers.
  bool isRef() const { return kind >= Kind::String; }
};

class TypeTable {
  // First, because the initializers below already add to it.
  std::vector<std::unique_ptr<Type>> types_;

 public:
  const Type* const voidType = add({.kind = Type::Kind::Void, .name = "void"});
  const Type* const intType = add({.kind = Type::Kind::Int, .name = "int"});
  const Type* const floatType = add({.kind = Type::Kind::Float, .name = "float"});
  const Type* const boolType = add({.kind = Type::Kind::Bool, .name = "bool"});
  const Type* const stringType = add({.kind = Type::Kind::String, .name = "string"});

  const Type* array(const Type* element);
  const Type* function(std::vector<const Type*> params, const Type* returnType);

  // Structs are equal by declaration, not by shape, so this always adds a new
  // type. The caller fills in the fields once all struct names are known.
  Type* newStruct(std::string name);

 private:
  Type* add(Type type);
};

}  // namespace loonie
