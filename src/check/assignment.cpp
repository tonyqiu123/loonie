// Assignments: `x = v`, `x += v` and `(x, y) = v`, where x can be a variable, a field or an
// item.
#include <algorithm>
#include <format>
#include <utility>

#include "check/checker.h"
#include "optimizer.h"

namespace loonie {
namespace {

using Kind = Type::Kind;

StmtPtr statement(const syntax::Stmt& s, Loc loc, StmtNode node) {
  return std::make_unique<Stmt>(Stmt{loc, s.range, std::move(node)});
}

}  // namespace

// Reports a target that has a place but may not change.
bool Checker::canAssign(const Expr& target, Loc loc) {
  if (isLiteral(target)) {  // the checker has put the value in place of the name
    error({Code::CannotChange, loc, "cannot assign to a constant", "declare it with let"});
    return false;
  }
  if (const auto* name = std::get_if<Name>(&target.node)) {
    Symbol& symbol = *name->symbol;
    if (symbol.kind == Symbol::Kind::Function) {
      error({Code::CannotChange, loc, std::format("cannot assign to function '{}'", symbol.name)});
      return false;
    }
    if (symbol.kind == Symbol::Kind::LoopVariable) {
      error({Code::CannotChange, loc,
             std::format("cannot assign to loop variable '{}'", symbol.name),
             "copy it into a new variable, or use a while loop"});
      return false;
    }
    symbol.assigned = true;
  } else if (const auto* index = std::get_if<Index>(&target.node)) {
    if (index->object->type->is(Kind::String)) {
      error({Code::CannotChange, target.loc, "strings cannot be changed in place"});
      return false;
    }
  } else if (const auto* field = std::get_if<Field>(&target.node)) {
    if (field->object->type->isTuple()) {
      error({Code::CannotChange, target.loc, "tuples cannot be changed in place",
             "make a new one, or use a struct"});
      return false;
    }
  }
  return true;
}

// What the left side says, with the errors of a place that cannot change.
Checker::Place Checker::placeOf(const syntax::Expr& e, Loc loc) {
  Place place{.syntax = &e};
  const auto* item = std::get_if<syntax::Index>(&e.node);
  ExprPtr object = item ? infer(*item->object) : nullptr;
  if (object && usesMethods(object->type)) {
    place.set = itemMethod(object->type, "set", 3);
    if (place.set >= 0) {
      const Type* signature = signatureFor(place.set, object->type);
      place.index = expect(*item->index, signature->params[1], "the index");
      place.type = signature->params[2];
      place.target = std::move(object);
      return place;
    }
    error({Code::NotIndexable, loc,
           std::format("the items of {} cannot be set", object->type->name),
           "it has no method set(self, index, value)"});
    infer(*item->index, types_.errorType);
    return place;
  }
  place.target = object ? itemOf(std::move(object), *item, e) : infer(e);
  if (canAssign(*place.target, loc)) place.type = place.target->type;
  return place;
}

StmtNode Checker::store(Place place, ExprPtr value) {
  if (place.set < 0) return AssignStmt{std::move(place.target), std::move(value), std::nullopt};
  if (place.type->hasError || place.index->type->hasError) return BlockStmt{};
  std::vector<ExprPtr> args;
  args.push_back(std::move(place.target));
  args.push_back(std::move(place.index));
  args.push_back(std::move(value));
  return ExprStmt{callMethod(place.set, std::move(args), *place.syntax)};
}

// (a, b) = value becomes { let items = value; a = items.0; b = items.1; }, so the whole
// value is there before the first place changes, as in (a, b) = (b, a).
StmtNode Checker::assignTuple(const syntax::AssignStmt& n, const syntax::TupleLit& target,
                              const syntax::Stmt& s) {
  std::vector<Place> places;
  Types types;
  for (const auto& item : target.items) {
    places.push_back(placeOf(*item, item->loc));
    types.push_back(places.back().type ? places.back().type : types_.errorType);
  }
  bool isWrong = std::ranges::any_of(types, &Type::hasError);
  const Type* type =
      isWrong ? types_.errorType : typeCopy(tupleOf(types.size(), s.loc), types, s.loc);
  ExprPtr value = expect(*n.value, type, "the assigned value");
  Symbol* items = newSymbol("items", type, Symbol::Kind::Variable, s.loc);
  BlockStmt result;
  result.body.push_back(statement(s, s.loc, LetStmt{std::move(value), items}));
  for (size_t i = 0; i < places.size() && !isWrong; ++i) {
    const syntax::Expr& e = *target.items[i];
    Field item{makeExpr(e, type, Name{items}), std::to_string(i), static_cast<int>(i)};
    result.body.push_back(statement(
        s, e.loc, store(std::move(places[i]), makeExpr(e, types[i], std::move(item)))));
  }
  return result;
}

StmtNode Checker::check(const syntax::AssignStmt& n, const syntax::Stmt& s) {
  if (const auto* tuple = std::get_if<syntax::TupleLit>(&n.target->node)) {
    return assignTuple(n, *tuple, s);
  }
  Place place = placeOf(*n.target, s.loc);
  const Type* type = place.type ? place.type : types_.errorType;
  bool isVariable = place.set < 0 && place.type;
  const auto* name = isVariable ? std::get_if<Name>(&place.target->node) : nullptr;
  if (!n.compound) {
    ExprPtr value = expect(*n.value, type,
                           name ? std::format("the value of '{}'", name->symbol->name)
                                : "the assigned value");
    return store(std::move(place), std::move(value));
  }

  auto [op, opLoc] = *n.compound;
  if (place.set >= 0) return changeItem(std::move(place), n, s);
  AssignStmt assign{.target = std::move(place.target), .value = infer(*n.value, type),
                    .compound = {}};
  const Type* result = binaryType(op, type, assign.value->type, opLoc);
  if (name) {
    // A variable can be read twice without harm, so x += e becomes x = x + e.
    ExprPtr old = makeExpr(*n.target, type, Name{name->symbol});
    assign.value = std::make_unique<Expr>(
        Expr{opLoc, s.range, result, Binary{op, std::move(old), std::move(assign.value)}});
  } else {
    assign.compound = {op, opLoc};
  }
  return assign;
}

// map[key] += value becomes { let object = map; let index = key;
// object.set(index, object.at(index) + value); }
StmtNode Checker::changeItem(Place place, const syntax::AssignStmt& n, const syntax::Stmt& s) {
  const syntax::Expr& e = *n.target;
  auto [op, opLoc] = *n.compound;
  Symbol* object = newSymbol("object", place.target->type, Symbol::Kind::Variable, e.loc);
  Symbol* index = newSymbol("index", place.index->type, Symbol::Kind::Variable, e.loc);
  BlockStmt result;
  result.body.push_back(statement(s, e.loc, LetStmt{std::move(place.target), object}));
  result.body.push_back(statement(s, e.loc, LetStmt{std::move(place.index), index}));
  place.target = makeExpr(e, object->type, Name{object});
  place.index = makeExpr(e, index->type, Name{index});

  ExprPtr old = callItem(makeExpr(e, object->type, Name{object}),
                         makeExpr(e, index->type, Name{index}), e);
  ExprPtr value = infer(*n.value, old->type);
  const Type* type = binaryType(op, old->type, value->type, opLoc);
  if (!fits(type, place.type)) {
    error({Code::WrongType, opLoc,
           std::format("the assigned value must be {}, but this is {}", place.type->name,
                       type->name)});
  }
  value = std::make_unique<Expr>(
      Expr{opLoc, s.range, type, Binary{op, std::move(old), std::move(value)}});
  if (type->hasError) return BlockStmt{};
  result.body.push_back(statement(s, s.loc, store(std::move(place), std::move(value))));
  return result;
}

}  // namespace loonie
