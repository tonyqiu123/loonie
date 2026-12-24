#include "walk.h"

namespace loonie {
namespace {

using namespace syntax;

// One overload per node type that has children, so a new node with children has to
// be added here. The template takes the ones that have none.
class Walker {
 public:
  explicit Walker(SyntaxVisitor& visitor) : visitor_(visitor) {}

  void visit(const Block& block) {
    for (const StmtPtr& stmt : block) {
      visitor_.enter(*stmt);
      std::visit([&](const auto& node) { children(node); }, stmt->node);
    }
  }

 private:
  void visit(const ExprPtr& expr) {
    if (!expr) return;  // optional parts, such as the end of a slice
    visitor_.enter(*expr);
    std::visit([&](const auto& node) { children(node); }, expr->node);
  }
  void visit(const std::vector<ExprPtr>& list) {
    for (const ExprPtr& expr : list) visit(expr);
  }
  void visit(const Pattern& pattern) {
    visit(pattern.literal);
    for (const Pattern& part : pattern.parts) visit(part);
  }
  void visit(const ValueBlock& block) { all(block.stmts, block.value); }
  void visit(const Arm& arm) { all(arm.pattern, arm.guard, arm.body); }
  void visit(const std::unique_ptr<Function>& function) {
    visitor_.enter(*function);
    visit(function->body);
    visit(function->result);
  }

  template <typename... Parts>
  void all(const Parts&... parts) { (visit(parts), ...); }

  template <typename Leaf>
  void children(const Leaf&) {
    static_assert(std::is_empty_v<Leaf> || std::is_same_v<Leaf, IntLit> ||
                  std::is_same_v<Leaf, FloatLit> || std::is_same_v<Leaf, BoolLit> ||
                  std::is_same_v<Leaf, CharLit> || std::is_same_v<Leaf, StringLit> ||
                  std::is_same_v<Leaf, Name> || std::is_same_v<Leaf, StructStmt> ||
                  std::is_same_v<Leaf, EnumStmt> || std::is_same_v<Leaf, ImportStmt>);
  }
  void children(const Interpolation& n) { visit(n.values); }
  void children(const Unary& n) { visit(n.operand); }
  void children(const Binary& n) { all(n.left, n.right); }
  void children(const Call& n) { all(n.callee, n.args); }
  void children(const Index& n) { all(n.object, n.index); }
  void children(const Slice& n) { all(n.object, n.from, n.to); }
  void children(const Field& n) { visit(n.object); }
  void children(const ArrayLit& n) { visit(n.items); }
  void children(const TupleLit& n) { visit(n.items); }
  void children(const ArrayFill& n) { all(n.value, n.count); }
  void children(const Lambda& n) { visit(n.function); }
  void children(const If& n) {
    if (n.pattern) visit(*n.pattern);
    all(n.condition, n.thenBlock);
    if (n.elseBlock) visit(*n.elseBlock);
  }
  void children(const Match& n) {
    visit(n.subject);
    for (const Arm& arm : n.arms) visit(arm);
  }
  void children(const Try& n) { visit(n.operand); }

  void children(const LetStmt& n) { visit(n.init); }
  void children(const LetPatternStmt& n) {
    all(n.pattern, n.init);
    if (n.elseBlock) visit(*n.elseBlock);
  }
  void children(const ConstStmt& n) { visit(n.init); }
  void children(const AssignStmt& n) { all(n.target, n.value); }
  void children(const ExprStmt& n) { visit(n.expr); }
  void children(const WhileLetStmt& n) { all(n.pattern, n.value, n.body); }
  void children(const WhileStmt& n) { all(n.condition, n.body); }
  void children(const ForStmt& n) { all(n.from, n.to, n.body); }
  void children(const ForEachStmt& n) { all(n.item, n.items, n.body); }
  void children(const ReturnStmt& n) { visit(n.value); }
  void children(const BlockStmt& n) { visit(n.body); }
  void children(const FnStmt& n) { visit(n.function); }
  void children(const ImplStmt& n) { functions(n.functions); }
  void children(const InterfaceStmt& n) { functions(n.functions); }
  void functions(const std::vector<std::unique_ptr<Function>>& list) {
    for (const auto& function : list) visit(function);
  }

  SyntaxVisitor& visitor_;
};

}  // namespace

void walk(const syntax::Block& block, SyntaxVisitor& visitor) { Walker(visitor).visit(block); }

}  // namespace loonie
