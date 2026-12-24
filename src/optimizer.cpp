#include "optimizer.h"

#include <optional>

#include "value.h"

namespace loonie {
namespace {

std::optional<ExprNode> foldInt(BinaryOp op, int64_t a, int64_t b) {
  switch (op) {
    case BinaryOp::Add: return IntLit{wrapAdd(a, b)};
    case BinaryOp::Sub: return IntLit{wrapSub(a, b)};
    case BinaryOp::Mul: return IntLit{wrapMul(a, b)};
    case BinaryOp::Div:
    case BinaryOp::Mod:
      if (b == 0) return std::nullopt;  // left for the VM, which reports the error
      return IntLit{op == BinaryOp::Div ? wrapDiv(a, b) : wrapMod(a, b)};
    case BinaryOp::BitAnd: return IntLit{a & b};
    case BinaryOp::BitOr: return IntLit{a | b};
    case BinaryOp::BitXor: return IntLit{a ^ b};
    case BinaryOp::ShiftLeft: return IntLit{shiftLeft(a, b)};
    case BinaryOp::ShiftRight: return IntLit{shiftRight(a, b)};
    case BinaryOp::ShiftRightZero: return IntLit{shiftRightZero(a, b)};
    case BinaryOp::Eq: return BoolLit{a == b};
    case BinaryOp::Ne: return BoolLit{a != b};
    case BinaryOp::Lt: return BoolLit{a < b};
    case BinaryOp::Le: return BoolLit{a <= b};
    case BinaryOp::Gt: return BoolLit{a > b};
    case BinaryOp::Ge: return BoolLit{a >= b};
    default: return std::nullopt;
  }
}

std::optional<ExprNode> foldFloat(BinaryOp op, double a, double b) {
  switch (op) {
    case BinaryOp::Add: return FloatLit{a + b};
    case BinaryOp::Sub: return FloatLit{a - b};
    case BinaryOp::Mul: return FloatLit{a * b};
    case BinaryOp::Div: return FloatLit{a / b};
    case BinaryOp::Eq: return BoolLit{a == b};
    case BinaryOp::Ne: return BoolLit{a != b};
    case BinaryOp::Lt: return BoolLit{a < b};
    case BinaryOp::Le: return BoolLit{a <= b};
    case BinaryOp::Gt: return BoolLit{a > b};
    case BinaryOp::Ge: return BoolLit{a >= b};
    default: return std::nullopt;
  }
}

class Folder {
 public:
  explicit Folder(bool repl) : repl_(repl) {}

  void program(Block& stmts) {
    for (auto& stmt : stmts) {
      std::visit([&](auto& node) { fold(node); }, stmt->node);
      const auto* let = std::get_if<LetStmt>(&stmt->node);
      bool isDeclaration = std::holds_alternative<FnStmt>(stmt->node) ||
                           (let && let->init && isLiteral(*let->init));
      if (!isDeclaration) onlyDeclarationsSoFar_ = false;
    }
  }

  // Works from the leaves up. Literals have nothing to fold.
  void fold(Expr& e) {
    std::visit([&](auto& node) { fold(node, e); }, e.node);
  }

 private:
  void block(Block& stmts) {
    for (auto& stmt : stmts) std::visit([&](auto& node) { fold(node); }, stmt->node);
  }

  void fold(IntLit&, Expr&) {}
  void fold(FloatLit&, Expr&) {}
  void fold(BoolLit&, Expr&) {}
  void fold(StringLit&, Expr&) {}
  void fold(EnumLit& n, Expr&) {
    for (auto& arg : n.args) fold(*arg);
  }

  void fold(Name& n, Expr& e) {
    std::visit(
        [&](const auto& constant) {
          if constexpr (!std::is_same_v<std::decay_t<decltype(constant)>, std::monostate>) {
            e.node = constant;
          }
        },
        n.symbol->constant);
  }

  void fold(Unary& n, Expr& e) {
    fold(*n.operand);
    ExprNode& operand = n.operand->node;
    std::optional<ExprNode> result;
    if (auto* i = std::get_if<IntLit>(&operand)) result = IntLit{wrapSub(0, i->value)};
    if (auto* f = std::get_if<FloatLit>(&operand)) result = FloatLit{-f->value};
    if (auto* b = std::get_if<BoolLit>(&operand)) result = BoolLit{!b->value};
    if (result) e.node = std::move(*result);
  }

  void fold(Binary& n, Expr& e) {
    fold(*n.left);
    fold(*n.right);
    std::optional<ExprNode> result;
    if (n.op == BinaryOp::And || n.op == BinaryOp::Or) {
      // The left side alone can settle these. Otherwise the right side is the answer.
      if (auto* left = std::get_if<BoolLit>(&n.left->node)) {
        bool settled = left->value == (n.op == BinaryOp::Or);
        Expr answer = std::move(settled ? *n.left : *n.right);
        e = std::move(answer);
      }
      return;
    }
    if (auto [a, b] = both<IntLit>(n); a && b) {
      result = foldInt(n.op, a->value, b->value);
    } else if (auto [a, b] = both<FloatLit>(n); a && b) {
      result = foldFloat(n.op, a->value, b->value);
    } else if (auto [a, b] = both<StringLit>(n); a && b && n.op == BinaryOp::Add) {
      result = StringLit{a->value + b->value};
    }
    if (result) e.node = std::move(*result);
  }

  template <typename Literal>
  static std::pair<Literal*, Literal*> both(Binary& n) {
    return {std::get_if<Literal>(&n.left->node), std::get_if<Literal>(&n.right->node)};
  }

  void fold(Call& n, Expr& e) {
    if (n.target == Call::Target::Value) fold(*n.callee);
    for (auto& arg : n.args) fold(*arg);
    if (n.target != Call::Target::Builtin || n.builtin != Builtin::Float) return;
    if (const auto* i = std::get_if<IntLit>(&n.args[0]->node)) {
      e.node = FloatLit{static_cast<double>(i->value)};
    }
  }
  void fold(Index& n, Expr&) {
    fold(*n.object);
    fold(*n.index);
  }
  void fold(Field& n, Expr&) { fold(*n.object); }
  void fold(ArrayLit& n, Expr&) {
    for (auto& item : n.items) fold(*item);
  }
  void fold(ArrayFill& n, Expr&) {
    fold(*n.value);
    fold(*n.count);
  }
  void fold(Lambda& n, Expr&) { block(n.function->body); }
  void fold(BlockExpr& n, Expr&) {
    block(n.stmts);
    if (n.value) fold(*n.value);
  }

  void fold(LetStmt& n) {
    if (!n.init) return;
    fold(*n.init);
    Symbol& symbol = *n.symbol;
    if (symbol.assigned || !isLiteral(*n.init)) return;
    // A function can be called before the script reaches this `let`, and then
    // reading the variable must fail. That is impossible only if nothing but
    // declarations comes before it.
    bool alwaysInitialized = !symbol.captured || onlyDeclarationsSoFar_;
    if (symbol.topLevel && (repl_ || !alwaysInitialized)) return;
    std::visit(
        [&](const auto& node) {
          if constexpr (std::is_assignable_v<decltype(symbol.constant)&, decltype(node)>) {
            symbol.constant = node;
          }
        },
        n.init->node);
  }
  void fold(AssignStmt& n) {
    // The target is a place and not a value, so only the parts inside it fold.
    if (!std::holds_alternative<Name>(n.target->node)) fold(*n.target);
    fold(*n.value);
  }
  void fold(ExprStmt& n) { fold(*n.expr); }
  void fold(IfStmt& n) {
    fold(*n.condition);
    block(n.thenBlock);
    block(n.elseBlock);
  }
  void fold(MatchStmt& n) {
    fold(*n.subject);
    for (auto& arm : n.arms) block(arm.body);
    block(n.otherwise);
  }
  void fold(WhileStmt& n) {
    fold(*n.condition);
    block(n.body);
  }
  void fold(ForStmt& n) {
    fold(*n.from);
    fold(*n.to);
    block(n.body);
  }
  void fold(ReturnStmt& n) {
    if (n.value) fold(*n.value);
  }
  void fold(BlockStmt& n) { block(n.body); }
  void fold(FnStmt& n) { block(n.function->body); }
  void fold(LeaveStmt&) {}
  void fold(BreakStmt&) {}
  void fold(ContinueStmt&) {}

  bool repl_;
  bool onlyDeclarationsSoFar_ = true;
};

// --- Dead code ---

const bool* literalCondition(const ExprPtr& e) {
  const auto* literal = std::get_if<BoolLit>(&e->node);
  return literal ? &literal->value : nullptr;
}

// Simplifies one statement in place. Returns false if it can be removed. The
// bodies of lambdas are left alone, since they sit inside expressions.
bool isNeeded(Stmt& stmt) {
  if (auto* branch = std::get_if<IfStmt>(&stmt.node)) {
    removeDeadCode(branch->thenBlock);
    removeDeadCode(branch->elseBlock);
    if (const bool* condition = literalCondition(branch->condition)) {
      Block taken = std::move(*condition ? branch->thenBlock : branch->elseBlock);
      if (taken.empty()) return false;
      stmt.node = BlockStmt{std::move(taken)};
    }
  } else if (auto* match = std::get_if<MatchStmt>(&stmt.node)) {
    for (auto& arm : match->arms) removeDeadCode(arm.body);
    removeDeadCode(match->otherwise);
  } else if (auto* loop = std::get_if<WhileStmt>(&stmt.node)) {
    removeDeadCode(loop->body);
    const bool* condition = literalCondition(loop->condition);
    return !condition || *condition;
  } else if (auto* loop = std::get_if<ForStmt>(&stmt.node)) {
    removeDeadCode(loop->body);
  } else if (auto* block = std::get_if<BlockStmt>(&stmt.node)) {
    removeDeadCode(block->body);
  } else if (auto* fn = std::get_if<FnStmt>(&stmt.node)) {
    removeDeadCode(fn->function->body);
  } else if (auto* let = std::get_if<LetStmt>(&stmt.node)) {
    return std::holds_alternative<std::monostate>(let->symbol->constant);
  }
  return true;
}

}  // namespace

bool isLiteral(const Expr& e) {
  return std::holds_alternative<IntLit>(e.node) || std::holds_alternative<FloatLit>(e.node) ||
         std::holds_alternative<BoolLit>(e.node) || std::holds_alternative<StringLit>(e.node);
}

void foldConstants(Block& program, bool repl) { Folder(repl).program(program); }

void foldConstants(Expr& e) { Folder(false).fold(e); }

void removeDeadCode(Block& block) {
  Block kept;
  for (auto& stmt : block) {
    if (!isNeeded(*stmt)) continue;
    bool leaves = std::holds_alternative<ReturnStmt>(stmt->node) ||
                  std::holds_alternative<LeaveStmt>(stmt->node) ||
                  std::holds_alternative<BreakStmt>(stmt->node) ||
                  std::holds_alternative<ContinueStmt>(stmt->node);
    kept.push_back(std::move(stmt));
    if (leaves) break;
  }
  block = std::move(kept);
}

}  // namespace loonie
