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

ExprPtr Checker::infer(const syntax::Match& n, const syntax::Expr& e, const Type* expected) {
  return matchValue(n, e, expected, false);
}

// Whether this is a call of panic. As the value of an arm it fits every type.
bool Checker::neverReturns(const syntax::Expr& e) {
  const auto* call = std::get_if<syntax::Call>(&e.node);
  const auto* name = call ? std::get_if<syntax::Name>(&call->callee->node) : nullptr;
  const Symbol* symbol = name ? lookup(*name) : nullptr;
  return symbol && symbol->kind == Symbol::Kind::Library &&
         libraryFunctions()[symbol->library].neverReturns;
}

// Opens a scope with the variables of the pattern. The caller closes it.
Checker::Arm Checker::startArm(const syntax::Pattern& pattern, const Type* type) {
  scopes_.emplace_back();
  Arm arm{.pattern = check(pattern, type)};
  arm.variables = scopes_.back();
  return arm;
}

// As a statement, a match needs no values. As an expression it becomes a block that puts
// the value of the arm that runs into a variable.
ExprPtr Checker::matchValue(const syntax::Match& n, const syntax::Expr& e, const Type* expected,
                            bool isStatement) {
  ExprPtr subject = infer(*n.subject);
  const Type* type = subject->type;
  const Type* result = expected && !expected->hasUnknown ? expected : nullptr;
  if (isStatement) result = types_.voidType;
  std::vector<bool> waits;
  for (const syntax::Arm& arm : n.arms) {
    waits.push_back(!result && arm.value && needsExpectedType(*arm.value));
  }

  auto statement = [](Loc loc, Range range, StmtNode node) {
    return std::make_unique<Stmt>(Stmt{loc, range, std::move(node)});
  };
  bool before = reachable_;
  bool after = n.arms.empty();
  std::vector<Arm> arms(n.arms.size());
  std::vector<ExprPtr> values(n.arms.size());
  // The first value whose type is clear decides for the others.
  for (bool isLate : {false, true}) {
    for (size_t i = 0; i < arms.size(); ++i) {
      if (waits[i] != isLate) continue;
      const syntax::Arm& source = n.arms[i];
      reachable_ = before;
      arms[i] = startArm(source.pattern, type);
      if (source.guard) {
        arms[i].guardSyntax = source.guard.get();
        arms[i].guard = expect(*source.guard, types_.boolType, "the condition of an arm");
      }
      if (!source.value) {
        arms[i].body = block(source.body);
      } else if (neverReturns(*source.value)) {
        ExprPtr call = inferAllowVoid(*source.value, nullptr);
        // Read first, because a compiler may move `call` before it evaluates the others.
        Loc loc = call->loc;
        Range range = call->range;
        arms[i].body.push_back(statement(loc, range, ExprStmt{std::move(call)}));
      } else if (result && !result->is(Kind::Void)) {
        values[i] = expect(*source.value, result, "the value of this arm");
      } else {
        values[i] = inferAllowVoid(*source.value, expected);
        if (!result) result = values[i]->type;
      }
      arms[i].canComplete = reachable_;
      after |= reachable_;
      scopes_.pop_back();
    }
  }
  reachable_ = after;
  if (!result) result = types_.voidType;

  BlockExpr whole;
  Symbol* value = nullptr;
  if (!result->is(Kind::Void)) {
    value = newSymbol("value", result, Symbol::Kind::Variable, e.loc);
    whole.value = makeExpr(e, result, Name{value});
    whole.stmts.push_back(statement(e.loc, e.range, LetStmt{nullptr, value}));
  }
  for (size_t i = 0; i < arms.size(); ++i) {
    if (!values[i]) {
      if (value && arms[i].canComplete && !result->hasError) {
        error({Code::ArmWithoutValue, n.arms[i].pattern.loc,
               "this arm can end without giving a value",
               std::format("write => with a {} behind it, or leave with return, break or continue",
                           result->name)});
      }
      continue;
    }
    Loc loc = values[i]->loc;
    Range range = values[i]->range;
    if (value) {
      ExprPtr target = makeExpr(*n.arms[i].value, result, Name{value});
      arms[i].body.push_back(
          statement(loc, range, AssignStmt{std::move(target), std::move(values[i]), std::nullopt}));
    } else {
      arms[i].body.push_back(statement(loc, range, ExprStmt{std::move(values[i])}));
    }
  }
  std::ranges::move(lower(std::move(subject), std::move(arms), e.loc, MatchForm::Match),
                    std::back_inserter(whole.stmts));
  return makeExpr(e, result, std::move(whole));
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

StmtNode Checker::check(const syntax::IfLetStmt& n, const syntax::Stmt&) {
  ExprPtr value = infer(*n.value);
  bool before = reachable_;
  std::vector<Arm> arms(2);
  arms[0] = startArm(n.pattern, value->type);
  arms[0].body = block(n.thenBlock);
  scopes_.pop_back();
  bool afterThen = std::exchange(reachable_, before);
  arms[1].body = block(n.elseBlock);
  reachable_ |= afterThen;
  return BlockStmt{
      lower(std::move(value), std::move(arms), n.pattern.loc, MatchForm::Condition)};
}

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
