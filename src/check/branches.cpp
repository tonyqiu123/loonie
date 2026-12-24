// `if` and `match`, which run one of several blocks. Each of them is a statement and a value.
#include <format>
#include <iterator>
#include <utility>

#include "check/checker.h"
#include "library.h"

namespace loonie {

using Kind = Type::Kind;

// Whether this is a call of panic or exit. As the value of a branch it fits every type.
bool Checker::neverReturns(const syntax::Expr& e) {
  const auto* call = std::get_if<syntax::Call>(&e.node);
  const auto* name = call ? std::get_if<syntax::Name>(&call->callee->node) : nullptr;
  const Symbol* symbol = name ? lookup(*name) : nullptr;
  return symbol && symbol->kind == Symbol::Kind::Library &&
         libraryFunctions()[symbol->library].neverReturns;
}

StmtNode Checker::check(const syntax::ExprStmt& n, const syntax::Stmt&) {
  return asStatement(*n.expr);
}

StmtNode Checker::asStatement(const syntax::Expr& e) {
  const auto* match = std::get_if<syntax::Match>(&e.node);
  const auto* choice = std::get_if<syntax::If>(&e.node);
  if (!match && !choice) return ExprStmt{inferAllowVoid(e, nullptr)};
  ExprPtr whole = match ? matchValue(*match, e, nullptr, true) : ifValue(*choice, e, nullptr, true);
  Block& stmts = std::get<BlockExpr>(whole->node).stmts;
  if (stmts.size() == 1) return std::move(stmts[0]->node);
  return BlockStmt{std::move(stmts)};
}

ExprPtr Checker::infer(const syntax::If& n, const syntax::Expr& e, const Type* expected) {
  return ifValue(n, e, expected, false);
}

ExprPtr Checker::infer(const syntax::Match& n, const syntax::Expr& e, const Type* expected) {
  return matchValue(n, e, expected, false);
}

ExprPtr Checker::ifValue(const syntax::If& n, const syntax::Expr& e, const Type* expected,
                         bool isStatement) {
  std::vector<Branch> branches(2);
  branches[0] = {.loc = e.loc, .block = &n.thenBlock};
  branches[1] = {.loc = e.loc, .block = n.elseBlock ? &*n.elseBlock : nullptr};
  if (!n.pattern) {
    ExprPtr condition = expect(*n.condition, types_.boolType, "the condition");
    auto combine = [&](std::vector<Block> bodies) {
      Block result;
      result.push_back(std::make_unique<Stmt>(Stmt{
          e.loc, e.range,
          IfStmt{std::move(condition), std::move(bodies[0]), std::move(bodies[1])}}));
      return result;
    };
    return choose(e, branches, expected, isStatement, combine);
  }
  ExprPtr value = infer(*n.condition);
  std::vector<Arm> arms(2);
  branches[0].open = [&] { arms[0] = startArm(*n.pattern, value->type); };
  auto combine = [&](std::vector<Block> bodies) {
    for (size_t i = 0; i < arms.size(); ++i) arms[i].body = std::move(bodies[i]);
    return lower(std::move(value), std::move(arms), n.pattern->loc, MatchForm::Condition);
  };
  return choose(e, branches, expected, isStatement, combine);
}

ExprPtr Checker::matchValue(const syntax::Match& n, const syntax::Expr& e, const Type* expected,
                            bool isStatement) {
  ExprPtr subject = infer(*n.subject);
  std::vector<Arm> arms(n.arms.size());
  std::vector<Branch> branches;
  for (size_t i = 0; i < arms.size(); ++i) {
    const syntax::Arm& source = n.arms[i];
    auto open = [this, &arm = arms[i], &source, type = subject->type] {
      arm = startArm(source.pattern, type);
      if (!source.guard) return;
      arm.guardSyntax = source.guard.get();
      arm.guard = expect(*source.guard, types_.boolType, "the condition of an arm");
    };
    branches.push_back({.loc = source.pattern.loc, .block = &source.body, .open = open});
  }
  auto combine = [&](std::vector<Block> bodies) {
    for (size_t i = 0; i < arms.size(); ++i) arms[i].body = std::move(bodies[i]);
    return lower(std::move(subject), std::move(arms), e.loc, MatchForm::Match);
  };
  return choose(e, branches, expected, isStatement, combine);
}

// The result is a block. If the branches have values, it puts the one of the branch that
// runs into a variable. The first value whose type is clear decides for the others.
ExprPtr Checker::choose(const syntax::Expr& e, std::span<const Branch> branches,
                        const Type* expected, bool isStatement, const Combine& combine) {
  const Type* result = expected && !expected->hasUnknown ? expected : nullptr;
  if (isStatement) result = types_.voidType;
  Symbol* variable = nullptr;
  auto give = [&](const syntax::Expr& value) -> StmtNode {
    if (isStatement) return asStatement(value);
    if (neverReturns(value)) return ExprStmt{inferAllowVoid(value, nullptr)};
    bool isClear = result && !result->is(Kind::Void);
    ExprPtr given = isClear ? expect(value, result, "the value of this branch")
                            : inferAllowVoid(value, expected);
    if (!result) result = given->type;
    if (result->is(Kind::Void)) return ExprStmt{std::move(given)};
    if (!variable) variable = newSymbol("value", result, Symbol::Kind::Variable, e.loc);
    return AssignStmt{makeExpr(value, result, Name{variable}), std::move(given), std::nullopt};
  };

  std::vector<bool> waits;
  for (const Branch& branch : branches) {
    const syntax::Expr* value = branch.block ? branch.block->value.get() : nullptr;
    waits.push_back(!result && value && needsExpectedType(*value));
  }
  std::vector<Block> bodies(branches.size());
  std::vector<bool> lacksValue(branches.size());
  bool before = reachable_;
  bool after = branches.empty();
  for (bool isLate : {false, true}) {
    for (size_t i = 0; i < branches.size(); ++i) {
      if (waits[i] != isLate) continue;
      const Branch& branch = branches[i];
      const syntax::Expr* value = branch.block ? branch.block->value.get() : nullptr;
      reachable_ = before;
      size_t scopes = scopes_.size();
      if (branch.open) branch.open();
      scopes_.emplace_back();
      if (branch.block) {
        bodies[i] = statements(branch.block->stmts, [&] {
          Block last;
          if (!value) return last;
          StmtNode node = give(*value);
          last.push_back(std::make_unique<Stmt>(Stmt{value->loc, value->range, std::move(node)}));
          return last;
        });
      }
      scopes_.resize(scopes);
      lacksValue[i] = !value && reachable_;
      after |= reachable_;
    }
  }
  reachable_ = after;

  if (!result) result = types_.voidType;
  BlockExpr whole;
  if (!result->is(Kind::Void)) {
    if (!variable) variable = newSymbol("value", result, Symbol::Kind::Variable, e.loc);
    whole.value = makeExpr(e, result, Name{variable});
    whole.stmts.push_back(
        std::make_unique<Stmt>(Stmt{e.loc, e.range, LetStmt{nullptr, variable}}));
  }
  for (size_t i = 0; i < branches.size(); ++i) {
    if (!lacksValue[i] || !variable || result->hasError) continue;
    const syntax::ValueBlock* block = branches[i].block;
    if (!block) {
      error({Code::ArmWithoutValue, branches[i].loc, "this 'if' gives no value without an else"});
      continue;
    }
    Loc last = block->stmts.empty() ? branches[i].loc : block->stmts.back()->loc;
    error({Code::ArmWithoutValue, last, "this block can end without giving a value",
           std::format("end it with a value of the type {} and no ';', or leave with return, "
                       "break or continue",
                       result->name)});
  }
  std::ranges::move(combine(std::move(bodies)), std::back_inserter(whole.stmts));
  return makeExpr(e, result, std::move(whole));
}

}  // namespace loonie
