#include "check/lower_match.h"

#include <algorithm>
#include <iterator>
#include <utility>

namespace loonie {

// Most arms are reached in one way, and then their body stands right there. The tree can
// also choose an arm in several places. Copies of the body would make the program grow
// quickly, so such an arm is only noted down as `chosen`, and it runs behind the tree.
Block MatchLowering::run(Decision& decision, ExprPtr subject, Symbol* whole) {
  loc_ = subject->loc;
  range_ = subject->range;
  whole_ = whole;
  subject_ = std::move(subject);
  findAliases(decision);

  Block tree;
  // A switch or a comparison reads the subject right away and once. Everything else needs
  // a variable for it.
  bool isReadOnce = builder_.uses(whole) == 1 &&
                    (std::holds_alternative<SwitchVariant>(decision.node) ||
                     std::holds_alternative<CompareLiteral>(decision.node));
  if (builder_.uses(whole) == 0) {
    add(tree, ExprStmt{std::move(subject_)});
  } else if (!isReadOnce) {
    ExprPtr value = std::move(subject_);
    add(tree, LetStmt{std::move(value), placeOf(whole)});
  }
  lower(tree, decision);

  Block result = std::move(shared_);
  if (chosen_) {
    Block first;
    add(first, LetStmt{expr(types_.intType, IntLit{-1}), chosen_});
    result.insert(result.begin(), std::move(first[0]));
  }
  std::ranges::move(tree, std::back_inserter(result));
  for (size_t i = 0; i < arms_.size(); ++i) {
    if (!isShared(i)) continue;
    Binary isChosen{BinaryOp::Eq, read(chosen_),
                    expr(types_.intType, IntLit{static_cast<int64_t>(i)})};
    add(result, IfStmt{expr(types_.boolType, std::move(isChosen)), std::move(arms_[i].body), {}});
  }
  return result;
}

void MatchLowering::findAliases(const Decision& decision) {
  std::visit(
      [&](const auto& node) {
        using Node = std::decay_t<decltype(node)>;
        if constexpr (std::is_same_v<Node, ChooseArm>) {
          if (!isShared(node.arm) && !arms_[node.arm].isDeclared) {
            for (const auto& [variable, value] : node.bindings) {
              if (builder_.uses(value) == 1) aliases_[value] = variable;
            }
          }
          if (node.next) findAliases(*node.next);
        } else if constexpr (std::is_same_v<Node, SwitchVariant>) {
          for (const auto& branch : node.cases) findAliases(*branch.next);
          if (node.otherwise) findAliases(*node.otherwise);
        } else if constexpr (std::is_same_v<Node, CompareLiteral>) {
          findAliases(*node.then);
          findAliases(*node.otherwise);
        } else if constexpr (std::is_same_v<Node, OpenStruct>) {
          findAliases(*node.next);
        }
      },
      decision.node);
}

// The variable that holds a value of the tree, or null if nobody reads it.
Symbol* MatchLowering::placeOf(Symbol* value) const {
  if (builder_.uses(value) == 0) return nullptr;
  auto alias = aliases_.find(value);
  return alias == aliases_.end() ? value : alias->second;
}

Block MatchLowering::lower(Decision& decision) {
  Block out;
  lower(out, decision);
  return out;
}

void MatchLowering::lower(Block& out, Decision& decision) {
  std::visit([&](auto& node) { lower(out, node); }, decision.node);
}

void MatchLowering::lower(Block& out, ChooseArm& choice) {
  Arm& arm = arms_[choice.arm];
  bool shared = isShared(choice.arm);
  for (const auto& [variable, value] : choice.bindings) {
    if (placeOf(value) == variable) continue;
    if (shared && !arm.isDeclared) add(shared_, LetStmt{nullptr, variable});
    if (shared || arm.isDeclared) {
      assign(out, variable, read(value));
    } else {
      add(out, LetStmt{read(value), variable});
    }
  }
  if (shared) arm.isDeclared = true;

  Block body;
  if (shared) {
    if (!chosen_) chosen_ = newSymbol_("chosen", types_.intType);
    assign(body, chosen_, expr(types_.intType, IntLit{static_cast<int64_t>(choice.arm)}));
  } else {
    body = std::move(arm.body);
  }
  if (!choice.next) {
    std::ranges::move(body, std::back_inserter(out));
    return;
  }
  ExprPtr guard = arm.guard ? std::move(arm.guard) : copyGuard_(choice.arm);
  add(out, IfStmt{std::move(guard), std::move(body), lower(*choice.next)});
}

void MatchLowering::lower(Block& out, SwitchVariant& decision) {
  MatchStmt match{.subject = read(decision.subject), .arms = {}, .otherwise = {}};
  for (auto& branch : decision.cases) {
    MatchStmt::Arm arm{std::move(branch.variants), {}, {}};
    for (Symbol* value : branch.values) arm.payload.push_back(placeOf(value));
    arm.body = lower(*branch.next);
    match.arms.push_back(std::move(arm));
  }
  if (decision.otherwise) match.otherwise = lower(*decision.otherwise);
  add(out, std::move(match));
}

void MatchLowering::lower(Block& out, CompareLiteral& decision) {
  ExprPtr condition;
  for (const Literal& literal : decision.literals) {
    ExprPtr test = read(decision.subject);
    if (const auto* boolean = std::get_if<BoolLit>(&literal)) {
      if (!boolean->value) test = expr(types_.boolType, Unary{UnaryOp::Not, std::move(test)});
    } else {
      ExprPtr value = std::visit(
          [&](const auto& node) { return expr(decision.subject->type, node); }, literal);
      test = expr(types_.boolType, Binary{BinaryOp::Eq, std::move(test), std::move(value)});
    }
    condition = condition ? expr(types_.boolType, Binary{BinaryOp::Or, std::move(condition),
                                                         std::move(test)})
                          : std::move(test);
  }
  add(out, IfStmt{std::move(condition), lower(*decision.then), lower(*decision.otherwise)});
}

void MatchLowering::lower(Block& out, OpenStruct& decision) {
  for (size_t i = 0; i < decision.values.size(); ++i) {
    Symbol* place = placeOf(decision.values[i]);
    if (!place) continue;
    Field field{read(decision.subject), decision.subject->type->fields[i].name,
                static_cast<int>(i)};
    add(out, LetStmt{expr(place->type, std::move(field)), place});
  }
  lower(out, *decision.next);
}

// --- Nodes ---

ExprPtr MatchLowering::read(Symbol* symbol) {
  if (symbol == whole_ && subject_) return std::move(subject_);
  Symbol* place = placeOf(symbol);
  Symbol* from = place ? place : symbol;
  return expr(from->type, Name{from});
}

ExprPtr MatchLowering::expr(const Type* type, ExprNode node) const {
  return std::make_unique<Expr>(Expr{loc_, range_, type, std::move(node)});
}

void MatchLowering::add(Block& out, StmtNode node) const {
  out.push_back(std::make_unique<Stmt>(Stmt{loc_, range_, std::move(node)}));
}

void MatchLowering::assign(Block& out, Symbol* symbol, ExprPtr value) const {
  symbol->assigned = true;
  add(out, AssignStmt{expr(symbol->type, Name{symbol}), std::move(value), {}});
}

}  // namespace loonie
