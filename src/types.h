// Static types. Each distinct type exists once, so two types are equal exactly
// when their pointers are equal.
#pragma once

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

struct Type {
  // The first three never leave the checker. Error is the type of an expression that
  // has already been reported. It fits everywhere, so one mistake gives one error.
  // Parameter is the T of a generic declaration. Unknown is a part of an expected type
  // that is still to be inferred.
  enum class Kind {
    Error, Parameter, Unknown, Void, Int, Float, Bool, Char, String, Array, Function, Struct
  };

  Kind kind;
  std::string name;                   // as written in source: "[int]", "Pair<int, bool>"
  const Type* element = nullptr;      // Array
  std::vector<const Type*> params;    // Function
  const Type* returnType = nullptr;   // Function
  std::vector<FieldInfo> fields;      // Struct
  std::vector<uint8_t> refFields;     // Struct: which fields the collector must follow
  Loc loc = {};                       // Struct: where it is declared
  int generic = -1;                   // Struct: the number of the declaration it is a copy of
  std::vector<const Type*> args = {};  // Struct: the type arguments of that copy

  // Whether this type or a part of it is one of the first three kinds.
  bool hasError = false;
  bool hasParameter = false;
  bool hasUnknown = false;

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

  // Structs are equal by declaration, not by shape, so this always adds a new
  // type. The caller fills in the fields once all struct names are known.
  Type* newStruct(std::string name, Loc loc = {});
  // A copy of a generic struct for these type arguments.
  Type* newStruct(std::string name, Loc loc, int generic, std::vector<const Type*> args);
  // Each type parameter is a type of its own, even if another one has the same name.
  const Type* newParameter(std::string name);

 private:
  Type* add(Type type);

  std::unordered_map<const Type*, const Type*> arrays_;  // by element
  std::map<std::vector<const Type*>, const Type*> functions_;  // by parameters and result
};

}  // namespace loonie
