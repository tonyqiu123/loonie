// What has items: `len(x)`, `x[i]`, `x[a..b]` and the loops over the items. Arrays and strings
// do it themselves. For a type of the program, len(x) is x.size() and x[i] is x.at(i), and a
// loop asks x.iterate() for a function that gives the next item.
#include <format>
#include <iterator>
#include <utility>

#include "check/checker.h"

namespace loonie {
namespace {

using Kind = Type::Kind;

}  // namespace

bool Checker::usesMethods(const Type* type) const {
  return !type->is(Kind::Array) && !type->is(Kind::String) && !type->hasError;
}

// The number of the method with that many parameters, or -1.
int Checker::itemMethod(const Type* type, const std::string& name, size_t params) {
  int method = plainMethodOf(type, name);
  if (method < 0 || signatureFor(method, type)->params.size() != params) return -1;
  return method;
}

ExprPtr Checker::lengthOf(ExprPtr object, const syntax::Expr& e) {
  const Type* type = object->type;
  if (!usesMethods(type)) {
    return makeExpr(e, types_.intType, builtinCallOf(Builtin::Len, std::move(object)));
  }
  int method = itemMethod(type, "size", 1);
  if (method < 0 || signatureFor(method, type)->returnType != types_.intType) {
    bool canHaveMethod = type->is(Kind::Struct) || type->is(Kind::Enum);
    return fail(e, {Code::WrongType, object->loc,
                    std::format("'len' needs an array or a string, but this is {}", type->name),
                    canHaveMethod ? "it has no method size(self) -> int" : ""});
  }
  std::vector<ExprPtr> args;
  args.push_back(std::move(object));
  return callMethod(method, std::move(args), e);
}

ExprPtr Checker::infer(const syntax::Index& n, const syntax::Expr& e, const Type*) {
  return itemOf(infer(*n.object), n, e);
}

ExprPtr Checker::itemOf(ExprPtr object, const syntax::Index& n, const syntax::Expr& e) {
  const Type* type = object->type;
  if (usesMethods(type)) {
    int method = itemMethod(type, "at", 2);
    const Type* want = method < 0 ? types_.errorType : signatureFor(method, type)->params[1];
    ExprPtr index = expect(*n.index, want, "the index");
    if (index->type->hasError) return placeholder(e, types_.errorType);
    return callItem(std::move(object), std::move(index), e);
  }
  ExprPtr index = expect(*n.index, types_.intType, "the index");
  const Type* item = type->is(Kind::Array)    ? type->element
                     : type->is(Kind::String) ? types_.charType
                                              : types_.errorType;
  return makeExpr(e, item, Index{std::move(object), std::move(index)});
}

ExprPtr Checker::callItem(ExprPtr object, ExprPtr index, const syntax::Expr& e) {
  int method = itemMethod(object->type, "at", 2);
  if (method < 0) {
    bool canHaveMethod = object->type->is(Kind::Struct) || object->type->is(Kind::Enum);
    return fail(e, {Code::NotIndexable, object->loc,
                    std::format("cannot index into {}", object->type->name),
                    canHaveMethod ? "it has no method at(self, index)" : ""});
  }
  std::vector<ExprPtr> args;
  args.push_back(std::move(object));
  args.push_back(std::move(index));
  return callMethod(method, std::move(args), e);
}

ExprPtr Checker::infer(const syntax::Slice& n, const syntax::Expr& e, const Type*) {
  ExprPtr object = infer(*n.object);
  const Type* type = object->type;
  if (!type->is(Kind::Array) && !type->is(Kind::String) && !type->hasError) {
    error({Code::NotIndexable, object->loc, std::format("cannot take a slice of {}", type->name)});
    type = types_.errorType;
  }
  Call slice = builtinCallOf(Builtin::Slice, std::move(object));
  slice.args.push_back(n.from ? expect(*n.from, types_.intType, "the start of the slice")
                              : makeExpr(e, types_.intType, IntLit{0}));
  if (n.to) slice.args.push_back(expect(*n.to, types_.intType, "the end of the slice"));
  return makeExpr(e, type, std::move(slice));
}

// `for i, x in items { ... }` becomes a loop over the positions:
//
//   { let items = items; for i in 0..len(items) { let x = items[i]; { ... } } }
//
// So the length is read once, before the first round. In a string x is a char.
StmtNode Checker::check(const syntax::ForEachStmt& n, const syntax::Stmt&) {
  const syntax::Expr& e = *n.items;
  ExprPtr items = infer(e);
  const Type* type = items->type;
  const Type* element = types_.errorType;
  if (type->is(Kind::Array)) {
    element = type->element;
  } else if (type->is(Kind::String)) {
    element = types_.charType;
  } else if (!type->hasError) {
    return loopOverCalls(n, std::move(items));
  }

  scopes_.emplace_back();
  Symbol* all = newSymbol("items", type, Symbol::Kind::Variable, e.loc);
  Symbol* position =
      n.index ? declare(*n.index, types_.intType, Symbol::Kind::LoopVariable)
              : newSymbol("position", types_.intType, Symbol::Kind::LoopVariable, e.loc);
  auto nameOf = [&](Symbol* symbol) { return makeExpr(e, symbol->type, Name{symbol}); };
  auto statement = [&](Loc loc, StmtNode node) {
    return std::make_unique<Stmt>(Stmt{loc, e.range, std::move(node)});
  };

  ForStmt loop{.from = makeExpr(e, types_.intType, IntLit{0}),
               .to = makeExpr(e, types_.intType, builtinCallOf(Builtin::Len, nameOf(all))),
               .body = {},
               .symbol = position};
  ExprPtr current = makeExpr(e, element, Index{nameOf(all), nameOf(position)});
  if (n.item.kind == syntax::Pattern::Kind::Variable) {
    Symbol* item = declare({n.item.loc, n.item.name}, element, Symbol::Kind::LoopVariable);
    loop.body.push_back(statement(n.item.loc, LetStmt{std::move(current), item}));
    loop.body.push_back(statement(n.item.loc, BlockStmt{loopBody(n.body)}));
  } else {
    loop.body = takeApart(n.item, std::move(current), std::nullopt, Symbol::Kind::LoopVariable,
                          [&] { return loopBody(n.body); });
  }
  scopes_.pop_back();

  BlockStmt result;
  result.body.push_back(statement(e.loc, LetStmt{std::move(items), all}));
  result.body.push_back(statement(n.item.loc, std::move(loop)));
  return result;
}

// `for x in next` calls next() until it gives None:
//
//   while true { match next() { Some(x) => { ... }, None => break } }
//
// If the value is not a function, its method iterate() has to give one.
StmtNode Checker::loopOverCalls(const syntax::ForEachStmt& n, ExprPtr items) {
  const syntax::Expr& e = *n.items;
  const Type* given = items->type;
  if (int method = itemMethod(given, "iterate", 1); method >= 0) {
    std::vector<ExprPtr> self;
    self.push_back(std::move(items));
    items = callMethod(method, std::move(self), e);
  }
  const Type* type = items->type;
  const Type* next = type->is(Kind::Function) && type->params.empty() ? type->returnType : nullptr;
  bool isFine = next && next->is(Kind::Enum) && next->declaration == option_;
  if (!isFine && !type->hasError) {
    error({Code::NotIndexable, e.loc, std::format("cannot loop over {}", given->name),
           given->is(Kind::Int)
               ? "write a range, as in for i in 0..n"
               : "it needs a function fn() -> T? for the next item, or iterate(self) to give one"});
  }
  auto statement = [&](StmtNode node) {
    return std::make_unique<Stmt>(Stmt{n.item.loc, e.range, std::move(node)});
  };
  auto nameOf = [&](Symbol* symbol) { return makeExpr(e, symbol->type, Name{symbol}); };

  BlockStmt result;
  scopes_.emplace_back();
  Symbol* function = newSymbol("next", type, Symbol::Kind::Variable, e.loc);
  result.body.push_back(statement(LetStmt{std::move(items), function}));
  WhileStmt loop{.condition = makeExpr(e, types_.boolType, BoolLit{true}), .body = {}};
  if (n.index) {
    Symbol* count = newSymbol("count", types_.intType, Symbol::Kind::Variable, e.loc);
    count->assigned = true;
    ExprPtr start = makeExpr(e, types_.intType, IntLit{-1});
    result.body.push_back(statement(LetStmt{std::move(start), count}));
    ExprPtr one = makeExpr(e, types_.intType, IntLit{1});
    ExprPtr more =
        makeExpr(e, types_.intType, Binary{BinaryOp::Add, nameOf(count), std::move(one)});
    loop.body.push_back(statement(AssignStmt{nameOf(count), std::move(more), std::nullopt}));
    Symbol* position = declare(*n.index, types_.intType, Symbol::Kind::LoopVariable);
    loop.body.push_back(statement(LetStmt{nameOf(count), position}));
  }
  std::vector<Arm> arms(2);
  arms[0].pattern = {.kind = Pattern::Kind::Variant, .loc = n.item.loc};
  arms[0].pattern.parts.push_back(check(n.item, isFine ? next->args[0] : types_.errorType));
  arms[0].pattern.hasError = arms[0].pattern.parts[0].hasError;
  for (Symbol** variable : variablesOf(arms[0].pattern)) {
    (*variable)->kind = Symbol::Kind::LoopVariable;
  }
  arms[0].body = loopBody(n.body);
  arms[1].pattern = {.loc = n.item.loc};
  arms[1].body.push_back(statement(BreakStmt{}));
  scopes_.pop_back();
  if (!isFine) return BlockStmt{};

  ExprPtr call = makeExpr(e, next, Call{Call::Target::Value, nameOf(function), {}});
  Block body = lower(std::move(call), std::move(arms), n.item.loc, MatchForm::Let);
  std::ranges::move(body, std::back_inserter(loop.body));
  result.body.push_back(statement(std::move(loop)));
  return result;
}

}  // namespace loonie
