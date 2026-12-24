#include "ast.h"

#include <format>

namespace loonie {

std::string_view spelling(UnaryOp op) { return op == UnaryOp::Negate ? "-" : "!"; }

std::string_view spelling(BinaryOp op) {
  constexpr std::string_view names[] = {"+", "-",  "*", "/",  "%",  "==", "!=",
                                        "<", "<=", ">", ">=", "&&", "||"};
  return names[static_cast<int>(op)];
}

namespace {

class Dumper {
 public:
  std::string take() { return std::move(out_); }

  void block(const Block& stmts) {
    for (const auto& stmt : stmts) {
      std::visit([&](const auto& node) { dump(node); }, stmt->node);
    }
  }

 private:
  void line(const std::string& text) { out_ += std::string(indent_ * 2, ' ') + text + "\n"; }

  // Prints a node's own line, then its children one level deeper.
  template <typename Children>
  void nest(const std::string& text, Children children) {
    line(text);
    ++indent_;
    children();
    --indent_;
  }

  void expr(const Expr& e) {
    suffix_ = e.type ? " : " + e.type->name : "";
    std::visit([&](const auto& node) { dump(node); }, e.node);
  }

  void leaf(const std::string& text) { line(text + suffix_); }

  void tree(const std::string& text, std::initializer_list<const Expr*> children) {
    nest(text + suffix_, [&] {
      for (const Expr* child : children) expr(*child);
    });
  }

  void list(const std::string& text, const std::vector<ExprPtr>& children) {
    nest(text + suffix_, [&] {
      for (const auto& child : children) expr(*child);
    });
  }

  void dump(const IntLit& n) { leaf(std::format("Int {}", n.value)); }
  void dump(const FloatLit& n) { leaf(std::format("Float {}", n.value)); }
  void dump(const BoolLit& n) { leaf(std::format("Bool {}", n.value)); }
  void dump(const StringLit& n) { leaf(std::format("String \"{}\"", n.value)); }
  void dump(const NilLit&) { leaf("Nil"); }
  void dump(const Name& n) { leaf("Name " + n.name); }
  void dump(const Unary& n) { tree(std::format("Unary {}", spelling(n.op)), {n.operand.get()}); }
  void dump(const Binary& n) {
    tree(std::format("Binary {}", spelling(n.op)), {n.left.get(), n.right.get()});
  }
  void dump(const Index& n) { tree("Index", {n.object.get(), n.index.get()}); }
  void dump(const Field& n) { tree("Field ." + n.name, {n.object.get()}); }
  void dump(const ArrayLit& n) { list("Array", n.items); }
  void dump(const ArrayFill& n) { tree("ArrayFill", {n.value.get(), n.count.get()}); }
  void dump(const Lambda& n) { function("Lambda", *n.function); }
  void dump(const Call& n) {
    if (const auto* name = std::get_if<Name>(&n.callee->node)) {
      list("Call " + name->name, n.args);
      return;
    }
    nest("Call" + suffix_, [&] {
      expr(*n.callee);
      for (const auto& arg : n.args) expr(*arg);
    });
  }

  void function(const std::string& label, const Function& f) {
    std::string params;
    for (const Param& p : f.params) params += (params.empty() ? "" : ", ") + p.name;
    nest(std::format("{} {}({})", label, f.name, params), [&] { block(f.body); });
  }

  void dump(const LetStmt& n) {
    nest("Let " + n.name, [&] { expr(*n.init); });
  }
  void dump(const AssignStmt& n) {
    nest("Assign", [&] {
      expr(*n.target);
      expr(*n.value);
    });
  }
  void dump(const ExprStmt& n) { expr(*n.expr); }
  void dump(const IfStmt& n) {
    nest("If", [&] {
      expr(*n.condition);
      nest("Then", [&] { block(n.thenBlock); });
      if (!n.elseBlock.empty()) nest("Else", [&] { block(n.elseBlock); });
    });
  }
  void dump(const WhileStmt& n) {
    nest("While", [&] {
      expr(*n.condition);
      nest("Do", [&] { block(n.body); });
    });
  }
  void dump(const ForStmt& n) {
    nest("For " + n.name, [&] {
      expr(*n.from);
      expr(*n.to);
      nest("Do", [&] { block(n.body); });
    });
  }
  void dump(const ReturnStmt& n) {
    nest("Return", [&] {
      if (n.value) expr(*n.value);
    });
  }
  void dump(const BlockStmt& n) {
    nest("Block", [&] { block(n.body); });
  }
  void dump(const FnStmt& n) { function("Fn", *n.function); }
  void dump(const StructStmt& n) {
    std::string fields;
    for (const Param& f : n.fields) fields += (fields.empty() ? "" : ", ") + f.name;
    line(std::format("Struct {}({})", n.name, fields));
  }

  std::string out_;
  std::string suffix_;  // " : type" of the expression being printed
  int indent_ = 0;
};

}  // namespace

std::string dumpAst(const Block& program) {
  Dumper dumper;
  dumper.block(program);
  return dumper.take();
}

}  // namespace loonie
