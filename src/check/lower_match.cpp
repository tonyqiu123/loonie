#include "check/lower_match.h"

#include <algorithm>
#include <iterator>
#include <utility>

namespace loonie {

// Most arms are reached in one way, and then their body stands right there. The tree can
// also choose an arm in several places. Copies of the body would make the program grow
// quickly, so it stands behind the tree, and those places jump to it. With two such arms:
//
//   block with exit {        // leaving this one ends the match
//     block with exit {      // leaving this one runs the second shared arm
//       block with exit {    // leaving this one runs the first
//         the tree
//       }
//       body of the first shared arm, leave
//     }
//     body of the second
//   }
Block MatchLowering::run(Decision& decision, ExprPtr subject, Symbol* whole) {
  loc_ = subject->loc;
  range_ = subject->range;
  whole_ = whole;
  subject_ = std::move(subject);
  findAliases(decision);
  for (size_t i = 0; i < arms_.size(); ++i) {
    if (isShared(i)) sharedArms_.push_back(i);
  }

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
  if (sharedArms_.empty()) return tree;

  int count = static_cast<int>(sharedArms_.size());
  for (int i = 0; i < count; ++i) {
    Block outer;
    add(outer, BlockStmt{std::move(tree), true});
    std::ranges::move(arms_[sharedArms_[i]].body, std::back_inserter(outer));
    if (i + 1 < count) add(outer, LeaveStmt{count - 1 - i});
    tree = std::move(outer);
  }
  Block result = std::move(declarations_);
  add(result, BlockStmt{std::move(tree), true});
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
    if (shared && !arm.isDeclared) add(declarations_, LetStmt{nullptr, variable});
    if (shared || arm.isDeclared) {
      ExprPtr target = expr(variable->type, Name{variable});
      add(out, AssignStmt{std::move(target), read(value), {}});
    } else {
      add(out, LetStmt{read(value), variable});
    }
  }
  if (shared) arm.isDeclared = true;

  Block body;
  if (shared) {
    auto place = std::ranges::find(sharedArms_, choice.arm);
    add(body, LeaveStmt{static_cast<int>(place - sharedArms_.begin())});
  } else {
    body = std::move(arm.body);
    if (!sharedArms_.empty()) add(body, LeaveStmt{static_cast<int>(sharedArms_.size())});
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

}  // namespace loonie
