// Patterns: which variant, struct or literal each part names, and what type its
// variables have.
#include <format>
#include <utility>

#include "check/checker.h"

namespace loonie {
namespace {

using Kind = Type::Kind;

Literal literalOf(const Expr& e) {
  if (const auto* number = std::get_if<IntLit>(&e.node)) return *number;
  if (const auto* boolean = std::get_if<BoolLit>(&e.node)) return *boolean;
  return std::get<StringLit>(e.node);
}

}  // namespace

// `canDeclare` is false in the alternatives of a | b, where a variable would have a
// value only sometimes.
Pattern Checker::check(const syntax::Pattern& p, const Type* type, bool canDeclare) {
  Pattern result{.loc = p.loc};
  switch (p.kind) {
    case syntax::Pattern::Kind::Any: break;
    case syntax::Pattern::Kind::Variable:
      if (!canDeclare) {
        result.hasError = true;
        if (scopes_.back().contains(p.name)) break;  // reported for another alternative
        error({Code::ExpectedPattern, p.loc,
               std::format("'{}' would have a value in only one of the alternatives", p.name),
               "use _ here, or write an arm for each alternative"});
        declare({p.loc, p.name}, types_.errorType, Symbol::Kind::Variable);
        break;
      }
      result.variable = declare({p.loc, p.name}, type, Symbol::Kind::Variable);
      break;
    case syntax::Pattern::Kind::Literal: return checkLiteral(*p.literal, type, p.loc);
    case syntax::Pattern::Kind::Variant: return checkVariant(p, type, canDeclare);
    case syntax::Pattern::Kind::Tuple: return checkTuple(p, type, canDeclare);
    case syntax::Pattern::Kind::OneOf:
      result.kind = Pattern::Kind::OneOf;
      for (const syntax::Pattern& part : p.parts) {
        result.parts.push_back(check(part, type, false));
        result.hasError |= result.parts.back().hasError;
      }
      break;
  }
  return result;
}

Pattern Checker::checkLiteral(const syntax::Expr& e, const Type* type, Loc loc) {
  Pattern result{.kind = Pattern::Kind::Literal, .loc = loc};
  ExprPtr literal = infer(e);
  result.hasError = type->hasError || literal->type->hasError;
  if (result.hasError) return result;
  if (literal->type != type) {
    error({Code::WrongType, loc,
           std::format("this pattern is {}, but the value is {}", literal->type->name,
                       type->name)});
    result.hasError = true;
    return result;
  }
  result.literal = literalOf(*literal);
  return result;
}

Pattern Checker::checkTuple(const syntax::Pattern& p, const Type* type, bool canDeclare) {
  Pattern result{.kind = Pattern::Kind::Variant, .loc = p.loc};
  bool fits = type->isTuple() && type->fields.size() == p.parts.size();
  if (!fits && !type->hasError) {
    error({Code::WrongType, p.loc,
           std::format("this pattern is a tuple of {} items, but the value is {}", p.parts.size(),
                       type->name)});
  }
  result.hasError = !fits;
  // Checks the parts even if they do not belong to anything, for their variables.
  for (size_t i = 0; i < p.parts.size(); ++i) {
    const Type* item = fits ? type->fields[i].type : types_.errorType;
    result.parts.push_back(check(p.parts[i], item, canDeclare));
    result.hasError |= result.parts.back().hasError;
  }
  return result;
}

// A variant or a struct with what is inside, or the name of a constant.
Pattern Checker::checkVariant(const syntax::Pattern& p, const Type* type, bool canDeclare) {
  Pattern result{.kind = Pattern::Kind::Variant, .loc = p.loc};
  // Checks the parts even if they do not belong to anything, for their variables.
  auto failed = [&](std::optional<Diagnostic> diagnostic) {
    if (diagnostic) error(std::move(*diagnostic));
    for (const syntax::Pattern& part : p.parts) check(part, types_.errorType, canDeclare);
    result.hasError = true;
    return std::move(result);
  };
  if (type->hasError) return failed(std::nullopt);

  Types inside;
  const Declaration* decl = type->declaration >= 0 ? &declarations_[type->declaration] : nullptr;
  if (type->is(Kind::Enum) && (p.owner.empty() || p.owner == decl->name)) {
    if (!p.owner.empty()) recordUse(p.ownerLoc, decl->loc);
    auto variant = std::ranges::find(type->variants, p.name, &Variant::name);
    if (variant == type->variants.end()) {
      Candidates known;
      for (const Variant& other : type->variants) known[other.name] = other.loc;
      return failed({{Code::UnknownVariant, p.loc,
                      std::format("enum '{}' has no variant '{}'", decl->name, p.name),
                      suggestFor({p.loc, p.name}, known)}});
    }
    result.variant = static_cast<int>(variant - type->variants.begin());
    inside = variant->payload;
    recordUse(p.loc, variant->loc);
  } else if (type->is(Kind::Struct) && p.owner.empty() && p.name == decl->name) {
    if (!mayUseFields(*decl, p.loc, true)) {
      result.hasError = true;
      return result;
    }
    for (const FieldInfo& field : type->fields) inside.push_back(field.type);
    recordUse(p.loc, decl->loc);
  } else {
    const Symbol* symbol = p.owner.empty() && !p.hasParts ? lookup(p.name) : nullptr;
    if (symbol && symbol->kind == Symbol::Kind::Constant) {
      syntax::Expr name{p.loc, {}, syntax::Name{p.name, {}}};
      return checkLiteral(name, type, p.loc);
    }
    return failed({{Code::WrongType, p.loc,
                    std::format("this pattern is {}, but the value is {}", p.name, type->name)}});
  }

  if (p.parts.size() != inside.size()) {
    std::string blanks;
    for (size_t i = 0; i < inside.size(); ++i) blanks += i ? ", _" : "_";
    return failed({{Code::WrongArgumentCount, p.loc,
                    std::format("'{}' has {}, but this pattern takes {}", p.name,
                                count(inside.size(), "value"), p.parts.size()),
                    inside.empty() ? std::format("write {}", p.name)
                                   : std::format("write {}({}) to skip {}", p.name, blanks,
                                                 inside.size() == 1 ? "it" : "them")}});
  }
  for (size_t i = 0; i < inside.size(); ++i) {
    result.parts.push_back(check(p.parts[i], inside[i], canDeclare));
    result.hasError |= result.parts.back().hasError;
  }
  return result;
}

}  // namespace loonie
