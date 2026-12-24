// match, if let, while let, let ... else and `?`. All of them compare a value with
// patterns, and all but the last go through lower().
#include <algorithm>
#include <format>
#include <iterator>
#include <utility>

#include "check/checker.h"
#include "check/lower_match.h"
#include "library.h"

namespace loonie {
namespace {

using Kind = Type::Kind;

std::string join(const std::vector<std::string>& items) {
  std::string text;
  for (const std::string& item : items) text += (text.empty() ? "" : ", ") + item;
  return text;
}

void collectVariables(Pattern& pattern, std::vector<Symbol**>& out) {
  if (pattern.variable) out.push_back(&pattern.variable);
  for (Pattern& part : pattern.parts) collectVariables(part, out);
}

}  // namespace

std::vector<Symbol**> variablesOf(Pattern& pattern) {
  std::vector<Symbol**> result;
  collectVariables(pattern, result);
  return result;
}

// Opens a scope with the variables of the pattern. The caller closes it.
Checker::Arm Checker::startArm(const syntax::Pattern& pattern, const Type* type) {
  scopes_.emplace_back();
  Arm arm{.pattern = check(pattern, type)};
  arm.variables = scopes_.back();
  return arm;
}

Block Checker::lower(ExprPtr subject, std::vector<Arm> arms, Loc loc, MatchForm form) {
  if (subject->type->hasError) return {};
  if (std::ranges::any_of(arms, [](const Arm& arm) { return arm.pattern.hasError; })) return {};
  auto newValue = [&](const std::string& name, const Type* type) {
    return newSymbol(name, type, Symbol::Kind::Variable, loc);
  };
  DecisionBuilder builder(newValue);
  for (const Arm& arm : arms) builder.addArm(arm.pattern, arm.guardSyntax != nullptr);
  Symbol* whole = newValue("subject", subject->type);
  DecisionPtr decision = builder.build(whole);
  reportCoverage(builder, loc, form);
  if (!builder.uncovered().empty()) return {};

  std::vector<MatchLowering::Arm> parts;
  for (Arm& arm : arms) {
    parts.push_back({std::move(arm.guard), std::move(arm.body), arm.isDeclared});
  }
  auto copyGuard = [&](size_t arm) {
    scopes_.push_back(arms[arm].variables);
    ExprPtr guard = infer(*arms[arm].guardSyntax);
    scopes_.pop_back();
    return guard;
  };
  MatchLowering lowering(types_, builder, copyGuard, std::move(parts));
  return lowering.run(*decision, std::move(subject), whole);
}

void Checker::reportCoverage(const DecisionBuilder& builder, Loc loc, MatchForm form) {
  if (builder.isTooLarge()) {
    error({Code::ProgramTooLarge, loc, "this match needs too many tests",
           "take it apart into smaller ones"});
    return;
  }
  if (!builder.uncovered().empty()) {
    std::string missing = join(builder.uncovered());
    if (form == MatchForm::Let) {
      error({Code::NotExhaustive, loc,
             missing == "_" ? "this pattern does not fit every value"
                            : std::format("this pattern does not fit {}", missing),
             "write else { ... } behind the value, with what to do then"});
      return;
    }
    error({Code::NotExhaustive, loc,
           missing == "_" ? "this match does not cover every value"
                          : std::format("this match does not cover {}", missing),
           "add what is missing, or `_ => ...` for everything else"});
  }
  for (const Pattern* pattern : builder.unreachable()) {
    if (form == MatchForm::Match) {
      error({Code::UnreachableArm, pattern->loc,
             "this can never match, because the patterns above cover it"});
    } else {
      error({Code::UnreachableArm, loc, "this pattern always matches",
             "use a plain let, which needs no other way"});
    }
  }
}

// --- One pattern ---

// while true { match value { pattern => body, _ => break } }
StmtNode Checker::check(const syntax::WhileLetStmt& n, const syntax::Stmt& s) {
  ExprPtr value = infer(*n.value);
  std::vector<Arm> arms(2);
  arms[0] = startArm(n.pattern, value->type);
  arms[0].body = loopBody(n.body);
  scopes_.pop_back();
  arms[1].body.push_back(std::make_unique<Stmt>(Stmt{s.loc, s.range, BreakStmt{}}));
  ExprPtr always = makeExpr(*n.value, types_.boolType, BoolLit{true});
  return WhileStmt{std::move(always),
                   lower(std::move(value), std::move(arms), n.pattern.loc, MatchForm::Condition)};
}

Block Checker::check(const syntax::LetPatternStmt& n, Loc loc, const Rest& rest) {
  ExprPtr value = n.type ? expect(*n.init, resolve(*n.type), "the value") : infer(*n.init);
  std::optional<Block> otherwise;
  if (n.elseBlock) {
    bool before = reachable_;
    otherwise = block(*n.elseBlock);
    if (reachable_ && before) {
      error({Code::ArmWithoutValue, loc, "the block after else has to leave",
             "end it with return, break or continue"});
    }
    reachable_ = before;
  }
  return takeApart(n.pattern, std::move(value), std::move(otherwise), Symbol::Kind::Variable,
                   rest);
}

// match value { pattern => { rest }, _ => { otherwise } }
Block Checker::takeApart(const syntax::Pattern& pattern, ExprPtr value,
                         std::optional<Block> otherwise, Symbol::Kind kind, const Rest& rest) {
  MatchForm form = otherwise ? MatchForm::Condition : MatchForm::Let;
  std::vector<Arm> arms(otherwise ? 2 : 1);
  arms[0].pattern = check(pattern, value->type);
  for (Symbol** variable : variablesOf(arms[0].pattern)) (*variable)->kind = kind;
  if (otherwise) arms[1].body = std::move(*otherwise);

  if (!scopes_.empty()) {
    arms[0].body = rest();
    return lower(std::move(value), std::move(arms), pattern.loc, form);
  }
  Block result = takeApartGlobals(std::move(arms), std::move(value), pattern.loc, form);
  std::ranges::move(rest(), std::back_inserter(result));
  return result;
}

// The rest of the program cannot go into the match, because check() sorts the top level by
// place. A global also counts as set from its `let` on, and the block after else can still
// use functions that read it. So the match fills variables of its own first.
Block Checker::takeApartGlobals(std::vector<Arm> arms, ExprPtr value, Loc loc, MatchForm form) {
  Range range = value->range;
  Block result, globals;
  // All of them get the same place, so that they stay together.
  auto add = [&](Block& to, StmtNode node) {
    to.push_back(std::make_unique<Stmt>(Stmt{loc, range, std::move(node)}));
  };
  arms[0].isDeclared = true;
  for (Symbol** place : variablesOf(arms[0].pattern)) {
    Symbol* symbol = *place;
    *place = newSymbol(symbol->name, symbol->type, Symbol::Kind::Variable, symbol->loc);
    add(result, LetStmt{nullptr, *place});
    auto read = std::make_unique<Expr>(Expr{symbol->loc, range, symbol->type, Name{*place}});
    add(globals, LetStmt{std::move(read), symbol});
  }
  add(result, BlockStmt{lower(std::move(value), std::move(arms), loc, form)});
  std::ranges::move(globals, std::back_inserter(result));
  return result;
}

// `operand?` gives the value inside a Some or an Ok. A None or an Err makes the
// function return at once, with the same None or Err.
ExprPtr Checker::infer(const syntax::Try& n, const syntax::Expr& e, const Type*) {
  ExprPtr operand = infer(*n.operand);
  const Type* type = operand->type;
  if (type->hasError) return placeholder(e, types_.errorType);
  bool isOption = type->is(Kind::Enum) && type->declaration == option_;
  bool isResult = type->is(Kind::Enum) && type->declaration == result_;
  if (!isOption && !isResult) {
    return fail(e, {Code::CannotPropagate, e.loc,
                    std::format("'?' needs an Option or a Result, but this is {}", type->name)});
  }
  const Type* returns = returnTypes_.empty() ? nullptr : returnTypes_.back();
  if (returns && returns->hasError) return placeholder(e, types_.errorType);
  bool canReturn = returns && returns->declaration == type->declaration &&
                   (isOption || returns->args[1] == type->args[1]);
  if (!canReturn) {
    std::string needed = isOption ? "an Option" : std::format("a Result<..., {}>",
                                                              type->args[1]->name);
    return fail(e, {Code::CannotPropagate, e.loc,
                    std::format("'?' can return early, so it needs a function that returns {}",
                                needed)});
  }

  // The prelude declares Option as Some, None and Result as Ok, Err, in this order.
  const Type* inside = type->args[0];
  auto newVariable = [&](const char* name, const Type* of) {
    return newSymbol(name, of, Symbol::Kind::Variable, e.loc);
  };
  auto statement = [&](StmtNode node) {
    return std::make_unique<Stmt>(Stmt{e.loc, e.range, std::move(node)});
  };
  Symbol* value = newVariable("value", inside);
  Symbol* good = newVariable("good", inside);
  MatchStmt::Arm succeeds{{0}, {good}, {}};
  succeeds.body.push_back(statement(AssignStmt{makeExpr(e, inside, Name{value}),
                                               makeExpr(e, inside, Name{good}), std::nullopt}));
  MatchStmt::Arm fails{{1}, {}, {}};
  EnumLit early{1, {}};
  if (isResult) {
    Symbol* bad = newVariable("error", type->args[1]);
    fails.payload.push_back(bad);
    early.args.push_back(makeExpr(e, bad->type, Name{bad}));
  }
  fails.body.push_back(statement(ReturnStmt{makeExpr(e, returns, std::move(early))}));

  MatchStmt match{.subject = std::move(operand), .arms = {}, .otherwise = {}};
  match.arms.push_back(std::move(succeeds));
  match.arms.push_back(std::move(fails));
  BlockExpr result;
  result.stmts.push_back(statement(LetStmt{nullptr, value}));
  result.stmts.push_back(statement(std::move(match)));
  result.value = makeExpr(e, inside, Name{value});
  return makeExpr(e, inside, std::move(result));
}

}  // namespace loonie
