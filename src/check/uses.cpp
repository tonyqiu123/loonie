// Records what the names in a program stand for, if somebody asked for it.
#include "check/uses.h"

#include <format>
#include <set>

#include "check/checker.h"
#include "check/suggest.h"

namespace loonie {
namespace {

using Kind = Declared::Kind;

// "int, [T]"
std::string listOf(const std::vector<const Type*>& types) {
  std::string text;
  for (const Type* type : types) text += (text.empty() ? "" : ", ") + type->name;
  return text;
}

// "<T: Ordered, U>", or "" if there are none
std::string listOf(const std::vector<syntax::TypeParam>& params) {
  std::string text;
  for (const syntax::TypeParam& param : params) {
    text += text.empty() ? "<" : ", ";
    text += param.text;
    for (size_t i = 0; i < param.bounds.size(); ++i) {
      text += (i == 0 ? ": " : " + ") + param.bounds[i].text;
    }
  }
  return text.empty() ? "" : text + ">";
}

std::string textOf(const syntax::Function& fn, const std::vector<const Type*>& params,
                   const Type* returnType) {
  std::string text = std::format("fn {}{}(", fn.name.text, listOf(fn.typeParams));
  for (size_t i = 0; i < params.size(); ++i) {
    text += i ? ", " : "";
    text += fn.params[i].name.text;
    if (i > 0 || !fn.hasSelf) text += ": " + params[i]->name;
  }
  text += ")";
  if (!returnType->is(Type::Kind::Void)) text += " -> " + returnType->name;
  return text;
}

}  // namespace

// The last one counts, because the text of a type is known only after its first use.
// Names that no program declares, such as Self, have no place.
void Checker::record(Kind kind, const syntax::Ident& name, std::string text) {
  if (!uses_ || isQuiet_ || name.loc.line == 0) return;
  uses_->declarations.insert_or_assign(name.loc,
                                       Declared{kind, name.text, std::move(text), name.loc});
}

void Checker::recordFunction(const syntax::Function& fn, const Types& params,
                             const Type* returnType, Kind kind) {
  if (uses_) record(kind, fn.name, textOf(fn, params, returnType));
}

// The type has its fields or variants already.
void Checker::recordType(const Declaration& decl) {
  if (!uses_) return;
  std::string inside;
  std::string name = decl.name + listOf(decl.typeParams);
  if (decl.structure) {
    bool hasPrivate = false;
    for (const FieldInfo& field : decl.gives->fields) {
      std::string text = std::format("{}: {}", field.name, field.type->name);
      record(Kind::Field, {field.loc, field.name}, std::format("{}.{}", decl.name, text));
      if (field.name.starts_with('_')) {
        hasPrivate = true;
      } else {
        inside += (inside.empty() ? " " : ", ") + text;
      }
    }
    if (hasPrivate) inside += inside.empty() ? " ..." : ", ...";
    record(Kind::Struct, {decl.loc, decl.name}, std::format("struct {} {{{} }}", name, inside));
    return;
  }
  for (const Variant& variant : decl.gives->variants) {
    std::string text = variant.name;
    if (!variant.payload.empty()) text += "(" + listOf(variant.payload) + ")";
    record(Kind::Variant, {variant.loc, variant.name}, std::format("{}.{}", decl.name, text));
    inside += (inside.empty() ? " " : ", ") + text;
  }
  record(Kind::Enum, {decl.loc, decl.name}, std::format("enum {} {{{} }}", name, inside));
}

void Checker::recordUse(Loc name, Loc declaration) {
  if (uses_ && !isQuiet_ && declaration.line > 0) uses_->names.emplace(name, declaration);
}

void Checker::recordUse(Loc name, Callee callee) {
  if (callee.declaration < 0) return;  // an error, which has been reported
  const Declaration& decl = declarations_[callee.declaration];
  recordUse(name, decl.enumeration ? variantLoc(callee) : decl.loc);
}

Loc Checker::variantLoc(Callee variant) const {
  return declarations_[variant.declaration].enumeration->variants[variant.variant].name.loc;
}

std::string Checker::suggestFor(const syntax::Ident& missing, const Candidates& known) {
  if (uses_ && !isQuiet_) uses_->missing.emplace(missing.loc, known);
  std::set<std::string> names;
  for (const auto& [name, loc] : known) names.insert(name);
  return suggest(missing.text, names);
}

}  // namespace loonie
