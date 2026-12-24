#include "tree.h"

#include <format>

#include "library.h"
#include "value.h"

namespace loonie {

std::string_view spelling(Builtin builtin) {
  constexpr std::string_view names[] = {
#define X(name, text) text,
      LOONIE_BUILTINS(X)
#undef X
  };
  return names[static_cast<int>(builtin)];
}

namespace {

class Dumper {
 public:
  std::vector<TreeLine> take() { return std::move(lines_); }

  void block(const Block& stmts) {
    for (const auto& stmt : stmts) {
      loc_ = stmt->loc;
      type_ = nullptr;
      std::visit([&](const auto& node) { dump(node); }, stmt->node);
    }
  }

 private:
  void line(const std::string& text) {
    lines_.push_back({depth_, text, type_ ? type_->name : "", loc_});
  }

  // Adds a node's own line, then its children one level deeper.
  template <typename Children>
  void nest(const std::string& text, Children children) {
    line(text);
    ++depth_;
    children();
    --depth_;
  }

  // A line that only groups the children after it, such as "Then".
  void group(const std::string& text, const Block& stmts, Loc loc) {
    type_ = nullptr;
    loc_ = loc;
    nest(text, [&] { block(stmts); });
  }

  void expr(const Expr& e) {
    type_ = e.type;
    loc_ = e.loc;
    std::visit([&](const auto& node) { dump(node); }, e.node);
  }

  void tree(const std::string& text, std::initializer_list<const Expr*> children) {
    nest(text, [&] {
      for (const Expr* child : children) expr(*child);
    });
  }

  void list(const std::string& text, const std::vector<ExprPtr>& children) {
    nest(text, [&] {
      for (const auto& child : children) expr(*child);
    });
  }

  void dump(const IntLit& n) {
    line(std::format("{} {}", type_->is(Type::Kind::Char) ? "Char" : "Int", n.value));
  }
  void dump(const FloatLit& n) { line("Float " + floatToString(n.value)); }
  void dump(const BoolLit& n) { line(std::format("Bool {}", n.value)); }
  void dump(const StringLit& n) { line(std::format("String \"{}\"", n.value)); }
  void dump(const EnumLit& n) { list("Variant " + type_->variants[n.variant].name, n.args); }
  void dump(const Name& n) { line("Name " + n.symbol->name); }
  void dump(const Unary& n) { tree(std::format("Unary {}", spelling(n.op)), {n.operand.get()}); }
  void dump(const Binary& n) {
    tree(std::format("Binary {}", spelling(n.op)), {n.left.get(), n.right.get()});
  }
  void dump(const Index& n) { tree("Index", {n.object.get(), n.index.get()}); }
  void dump(const Field& n) { tree("Field ." + n.name, {n.object.get()}); }
  void dump(const ArrayLit& n) { list("Array", n.items); }
  void dump(const ArrayFill& n) { tree("ArrayFill", {n.value.get(), n.count.get()}); }
  void dump(const Lambda& n) { function("Lambda", *n.function); }
  void dump(const BlockExpr& n) {
    nest("BlockExpr", [&] {
      block(n.stmts);
      if (n.value) expr(*n.value);
    });
  }
  void dump(const Call& n) {
    const Name* name = n.callee ? std::get_if<Name>(&n.callee->node) : nullptr;
    if (n.target == Call::Target::Builtin) {
      list(std::format("Call {}", spelling(n.builtin)), n.args);
    } else if (n.target == Call::Target::Library) {
      list(std::format("Call {}", libraryFunctions()[n.library].name), n.args);
    } else if (n.target == Call::Target::Struct) {
      list("New " + type_->name, n.args);
    } else if (name) {
      list("Call " + name->symbol->name, n.args);
    } else {
      nest("Call", [&] {
        expr(*n.callee);
        for (const auto& arg : n.args) expr(*arg);
      });
    }
  }

  void function(const std::string& label, const Function& f) {
    std::string params;
    for (const Symbol* p : f.params) params += (params.empty() ? "" : ", ") + p->name;
    nest(std::format("{} {}({})", label, f.name, params), [&] { block(f.body); });
  }

  void dump(const LetStmt& n) {
    nest("Let " + n.symbol->name, [&] {
      if (n.init) expr(*n.init);
    });
  }
  void dump(const AssignStmt& n) {
    nest(n.compound ? std::format("Assign {}=", spelling(n.compound->op)) : "Assign", [&] {
      expr(*n.target);
      expr(*n.value);
    });
  }
  void dump(const ExprStmt& n) { expr(*n.expr); }
  void dump(const IfStmt& n) {
    Loc loc = loc_;
    nest("If", [&] {
      expr(*n.condition);
      group("Then", n.thenBlock, loc);
      if (!n.elseBlock.empty()) group("Else", n.elseBlock, loc);
    });
  }
  void dump(const MatchStmt& n) {
    Loc loc = loc_;
    nest("Match", [&] {
      expr(*n.subject);
      const std::vector<Variant>& variants = n.subject->type->variants;
      for (const MatchStmt::Arm& arm : n.arms) {
        std::string label;
        for (int variant : arm.variants) {
          label += (label.empty() ? "" : " | ") + variants[variant].name;
        }
        std::string payload;
        for (const Symbol* symbol : arm.payload) {
          payload += (payload.empty() ? "" : ", ") + (symbol ? symbol->name : "_");
        }
        group(payload.empty() ? label : std::format("{}({})", label, payload), arm.body, loc);
      }
      if (!n.otherwise.empty()) group("Otherwise", n.otherwise, loc);
    });
  }
  void dump(const WhileStmt& n) {
    Loc loc = loc_;
    nest("While", [&] {
      expr(*n.condition);
      group("Do", n.body, loc);
    });
  }
  void dump(const ForStmt& n) {
    Loc loc = loc_;
    nest("For " + n.symbol->name, [&] {
      expr(*n.from);
      expr(*n.to);
      group("Do", n.body, loc);
    });
  }
  void dump(const ReturnStmt& n) {
    nest("Return", [&] {
      if (n.value) expr(*n.value);
    });
  }
  void dump(const BlockStmt& n) {
    nest(n.hasExit ? "Block with exit" : "Block", [&] { block(n.body); });
  }
  void dump(const LeaveStmt& n) { line("Leave " + std::to_string(n.levels)); }
  void dump(const BreakStmt&) { line("Break"); }
  void dump(const ContinueStmt&) { line("Continue"); }
  void dump(const FnStmt& n) { function("Fn", *n.function); }

  std::vector<TreeLine> lines_;
  int depth_ = 0;
  // Of the node being printed.
  const Type* type_ = nullptr;  // of the expression on the current line, if it is one
  Loc loc_;
};

}  // namespace

std::vector<TreeLine> describeTree(const Block& program) {
  Dumper dumper;
  dumper.block(program);
  return dumper.take();
}

std::string dumpTree(const Block& program) {
  std::string out;
  for (const TreeLine& line : describeTree(program)) {
    out += std::string(line.depth * 2, ' ') + line.text;
    if (!line.type.empty()) out += " : " + line.type;
    out += '\n';
  }
  return out;
}

}  // namespace loonie
