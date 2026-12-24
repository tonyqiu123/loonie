#include <algorithm>
#include <format>
#include <iterator>
#include <utility>

#include "check/checker.h"
#include "optimizer.h"

namespace loonie {
namespace {

using Kind = Type::Kind;

}  // namespace

std::unique_ptr<Function> Checker::function(const syntax::Function& fn, const Types& params,
                                            const Type* returnType) {
  auto result = std::make_unique<Function>(Function{
      .loc = fn.name.loc, .name = fn.name.text, .params = {}, .type = nullptr, .body = {}});
  returnTypes_.push_back(returnType);
  scopes_.emplace_back();
  bool outerReachable = std::exchange(reachable_, true);
  auto outerLoops = std::exchange(loops_, {});  // break cannot leave a function
  for (size_t i = 0; i < fn.params.size(); ++i) {
    result->params.push_back(declare(fn.params[i].name, params[i], Symbol::Kind::Variable));
  }
  if (fn.result) {
    result->body = this->result(*fn.result, returnType);
  } else {
    result->body = statements(fn.body);
    if (reachable_ && !returnType->is(Kind::Void)) {
      error({Code::MissingReturn, fn.name.loc,
             std::format("'{}' can reach its end without returning {}", fn.name.text,
                         returnType->name)});
    }
  }
  result->type = types_.function(params, returnType);
  loops_ = std::move(outerLoops);
  reachable_ = outerReachable;
  scopes_.pop_back();
  returnTypes_.pop_back();
  return result;
}

// The body of `fn(x) => e`. If nobody expects a certain type, `e` decides.
Block Checker::result(const syntax::Expr& e, const Type*& returnType) {
  bool isValue = returnType && !returnType->is(Kind::Void);
  ExprPtr value = isValue ? expect(e, returnType, "the result") : inferAllowVoid(e, nullptr);
  if (!returnType) returnType = value->type;
  StmtNode node;
  if (returnType->is(Kind::Void)) {
    node = ExprStmt{std::move(value)};
  } else {
    node = ReturnStmt{std::move(value)};
  }
  Block body;
  body.push_back(std::make_unique<Stmt>(Stmt{e.loc, e.range, std::move(node)}));
  return body;
}

Block Checker::statements(std::span<const syntax::StmtPtr> stmts) {
  Block result;
  for (size_t i = 0; i < stmts.size(); ++i) {
    const auto& stmt = stmts[i];
    if (const auto* let = std::get_if<syntax::LetPatternStmt>(&stmt->node)) {
      // The statements behind it become a part of what this returns.
      Rest rest = [&] { return statements(stmts.subspan(i + 1)); };
      std::ranges::move(check(*let, stmt->loc, rest), std::back_inserter(result));
      break;
    }
    auto checkNode = [&]<typename Node>(const Node& n) -> StmtNode {
      if constexpr (std::is_same_v<Node, syntax::LetPatternStmt>) {
        return BlockStmt{};  // handled above
      } else {
        return check(n, *stmt);
      }
    };
    StmtNode node = std::visit(checkNode, stmt->node);
    // Declarations of types and constants and generic functions leave nothing to run.
    if (std::holds_alternative<syntax::StructStmt>(stmt->node)) continue;
    if (std::holds_alternative<syntax::EnumStmt>(stmt->node)) continue;
    if (std::holds_alternative<syntax::ImplStmt>(stmt->node)) continue;
    if (std::holds_alternative<syntax::InterfaceStmt>(stmt->node)) continue;
    if (std::holds_alternative<syntax::ConstStmt>(stmt->node)) continue;
    if (std::holds_alternative<syntax::ImportStmt>(stmt->node)) continue;
    const auto* fn = std::get_if<syntax::FnStmt>(&stmt->node);
    if (fn && (fn->function->isExtern || declared_.contains(fn->function.get()))) continue;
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

StmtNode Checker::check(const syntax::ConstStmt& n, const syntax::Stmt&) {
  if (!scopes_.empty()) declareConstant(n);  // the others exist already
  return BlockStmt{};
}

StmtNode Checker::check(const syntax::ExprStmt& n, const syntax::Stmt&) {
  if (const auto* match = std::get_if<syntax::Match>(&n.expr->node)) {
    ExprPtr block = matchValue(*match, *n.expr, nullptr, true);
    return BlockStmt{std::move(std::get<BlockExpr>(block->node).stmts)};
  }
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
  scopes_.emplace_back();
  loop.symbol = declare(n.name, types_.intType, Symbol::Kind::LoopVariable);
  loop.body = loopBody(n.body);
  scopes_.pop_back();
  return loop;
}

Block Checker::loopBody(const syntax::Block& stmts) {
  bool before = reachable_;
  loops_.push_back(false);
  Block body = block(stmts);
  loops_.pop_back();
  reachable_ = before;
  return body;
}

StmtNode Checker::check(const syntax::ReturnStmt& n, const syntax::Stmt& s) {
  reachable_ = false;
  if (returnTypes_.empty()) {
    error({Code::MisplacedReturn, s.loc, "return outside of a function"});
    return ReturnStmt{};
  }
  const Type* want = returnTypes_.back();
  if (!want) {
    error({Code::MisplacedReturn, s.loc, "this function says nowhere what it returns",
           "write the type, as in fn(x: int) -> int => ..."});
    want = types_.errorType;
  }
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
  if (fn.isExtern) return BlockStmt{};
  if (auto generic = declared_.find(&fn); generic != declared_.end()) {
    checkBody(declarations_[generic->second]);
    return BlockStmt{};
  }
  // Top-level functions already have a symbol. A nested one is declared before
  // its body so it can call itself.
  auto found = functions_.find(&fn);
  Symbol* symbol = found != functions_.end() ? found->second : nullptr;
  if (!symbol) {
    const Type* type = signature(fn);
    symbol = declare(fn.name, type, Symbol::Kind::Function);
    recordFunction(fn, type->params, type->returnType);
  }
  return FnStmt{function(fn, symbol->type->params, symbol->type->returnType), symbol};
}

// See declareImports, declareTypes and declareInterfaces.
StmtNode Checker::check(const syntax::ImportStmt&, const syntax::Stmt&) { return BlockStmt{}; }
StmtNode Checker::check(const syntax::StructStmt&, const syntax::Stmt&) { return BlockStmt{}; }
StmtNode Checker::check(const syntax::EnumStmt&, const syntax::Stmt&) { return BlockStmt{}; }
StmtNode Checker::check(const syntax::InterfaceStmt&, const syntax::Stmt&) { return BlockStmt{}; }

StmtNode Checker::check(const syntax::ImplStmt& n, const syntax::Stmt&) {
  for (const auto& fn : n.functions) {
    // One that could not be declared has no number.
    if (auto found = declared_.find(fn.get()); found != declared_.end()) {
      checkBody(declarations_[found->second]);
    }
  }
  return BlockStmt{};
}

}  // namespace loonie
