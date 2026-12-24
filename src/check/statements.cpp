#include <format>
#include <utility>

#include "check/checker.h"

namespace loonie {
namespace {

using Kind = Type::Kind;

}  // namespace

std::unique_ptr<Function> Checker::function(const syntax::Function& fn, const Type* type) {
  auto result = std::make_unique<Function>(
      Function{.loc = fn.name.loc, .name = fn.name.text, .params = {}, .type = type, .body = {}});
  returnTypes_.push_back(type->returnType);
  scopes_.emplace_back();
  bool outerReachable = std::exchange(reachable_, true);
  auto outerLoops = std::exchange(loops_, {});  // break cannot leave a function
  for (size_t i = 0; i < fn.params.size(); ++i) {
    result->params.push_back(declare(fn.params[i].name, type->params[i], Symbol::Kind::Variable));
  }
  result->body = statements(fn.body);
  if (reachable_ && !type->returnType->is(Kind::Void)) {
    error({Code::MissingReturn, fn.name.loc,
           std::format("'{}' can reach its end without returning {}", fn.name.text,
                       type->returnType->name)});
  }
  loops_ = std::move(outerLoops);
  reachable_ = outerReachable;
  scopes_.pop_back();
  returnTypes_.pop_back();
  return result;
}

Block Checker::statements(const syntax::Block& stmts) {
  Block result;
  for (const auto& stmt : stmts) {
    if (std::holds_alternative<syntax::StructStmt>(stmt->node)) continue;  // see declareStructs
    StmtNode node = std::visit([&](const auto& n) { return check(n, *stmt); }, stmt->node);
    result.push_back(std::make_unique<Stmt>(Stmt{stmt->loc, stmt->range, std::move(node)}));
  }
  return result;
}

Block Checker::block(const syntax::Block& stmts) {
  scopes_.emplace_back();
  Block result = statements(stmts);
  scopes_.pop_back();
  return result;
}

StmtNode Checker::check(const syntax::LetStmt& n, const syntax::Stmt&) {
  LetStmt let;
  const Type* type;
  if (n.type) {
    type = resolve(*n.type);
    let.init = expect(*n.init, type, std::format("the value of '{}'", n.name.text));
  } else {
    let.init = infer(*n.init);
    type = let.init->type;
  }
  let.symbol = declare(n.name, type, Symbol::Kind::Variable);
  return let;
}

// Reports a target that has a place but may not change.
bool Checker::canAssign(const Expr& target, Loc loc) {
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
  }
  return true;
}

StmtNode Checker::check(const syntax::AssignStmt& n, const syntax::Stmt& s) {
  AssignStmt assign{.target = infer(*n.target), .value = {}, .compound = {}};
  const Type* type = assign.target->type;
  if (!canAssign(*assign.target, s.loc)) type = types_.errorType;
  const auto* name = std::get_if<Name>(&assign.target->node);
  if (!n.compound) {
    assign.value = expect(*n.value, type,
                          name ? std::format("the value of '{}'", name->symbol->name)
                               : "the assigned value");
    return assign;
  }

  auto [op, opLoc] = *n.compound;
  assign.value = infer(*n.value, type);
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

StmtNode Checker::check(const syntax::ExprStmt& n, const syntax::Stmt&) {
  return ExprStmt{inferAllowVoid(*n.expr, nullptr)};
}

StmtNode Checker::check(const syntax::IfStmt& n, const syntax::Stmt&) {
  IfStmt result{.condition = expect(*n.condition, types_.boolType, "the condition"),
                .thenBlock = {},
                .elseBlock = {}};
  bool before = reachable_;
  result.thenBlock = block(n.thenBlock);
  bool afterThen = std::exchange(reachable_, before);
  result.elseBlock = block(n.elseBlock);
  reachable_ |= afterThen;
  return result;
}

StmtNode Checker::check(const syntax::WhileStmt& n, const syntax::Stmt&) {
  WhileStmt loop{.condition = expect(*n.condition, types_.boolType, "the condition"), .body = {}};
  // Nothing comes after `while true` unless a break leaves it.
  const auto* literal = std::get_if<BoolLit>(&loop.condition->node);
  bool ends = !literal || !literal->value;
  bool before = reachable_;
  loops_.push_back(false);
  loop.body = block(n.body);
  reachable_ = before && (ends || loops_.back());
  loops_.pop_back();
  return loop;
}

StmtNode Checker::check(const syntax::ForStmt& n, const syntax::Stmt&) {
  ForStmt loop{.from = expect(*n.from, types_.intType, "the start of the range"),
               .to = expect(*n.to, types_.intType, "the end of the range"),
               .body = {},
               .symbol = nullptr};
  bool before = reachable_;
  scopes_.emplace_back();
  loop.symbol = declare(n.name, types_.intType, Symbol::Kind::LoopVariable);
  loops_.push_back(false);
  loop.body = block(n.body);
  loops_.pop_back();
  scopes_.pop_back();
  reachable_ = before;
  return loop;
}

StmtNode Checker::check(const syntax::ReturnStmt& n, const syntax::Stmt& s) {
  reachable_ = false;
  if (returnTypes_.empty()) {
    error({Code::MisplacedReturn, s.loc, "return outside of a function"});
    return ReturnStmt{};
  }
  const Type* want = returnTypes_.back();
  if (!n.value) {
    if (!want->is(Kind::Void)) {
      error({Code::MisplacedReturn, s.loc,
             std::format("this function must return {}", want->name)});
    }
    return ReturnStmt{};
  }
  if (want->is(Kind::Void)) {
    error({Code::MisplacedReturn, n.value->loc, "this function does not return a value",
           "add a return type, as in fn name() -> int"});
    want = types_.errorType;
  }
  return ReturnStmt{expect(*n.value, want, "the return value")};
}

StmtNode Checker::check(const syntax::BlockStmt& n, const syntax::Stmt&) {
  return BlockStmt{block(n.body)};
}

StmtNode Checker::check(const syntax::BreakStmt&, const syntax::Stmt& s) {
  if (loops_.empty()) {
    error({Code::NotInALoop, s.loc, "'break' outside of a loop"});
  } else if (reachable_) {
    loops_.back() = true;
  }
  reachable_ = false;
  return BreakStmt{};
}

StmtNode Checker::check(const syntax::ContinueStmt&, const syntax::Stmt& s) {
  if (loops_.empty()) error({Code::NotInALoop, s.loc, "'continue' outside of a loop"});
  reachable_ = false;
  return ContinueStmt{};
}

StmtNode Checker::check(const syntax::FnStmt& n, const syntax::Stmt&) {
  const syntax::Function& fn = *n.function;
  // Top-level functions already have a symbol. A nested one is declared before
  // its body so it can call itself.
  auto found = functions_.find(&fn);
  Symbol* symbol = found != functions_.end()
                       ? found->second
                       : declare(fn.name, signature(fn), Symbol::Kind::Function);
  return FnStmt{function(fn, symbol->type), symbol};
}

StmtNode Checker::check(const syntax::StructStmt&, const syntax::Stmt&) { return BlockStmt{}; }

}  // namespace loonie
