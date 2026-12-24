#include "syntax/dump.h"

#include <format>

#include "value.h"

namespace loonie::syntax {
namespace {

std::string at(Loc loc) { return std::format(" {}:{}+{}", loc.line, loc.column, loc.length); }

std::string over(Range range) {
  return std::format(" {}:{}-{}:{}", range.begin.line, range.begin.column, range.end.line,
                     range.end.column);
}

class Dumper {
 public:
  std::string take() { return std::move(out_); }

  void block(const Block& stmts) {
    for (const StmtPtr& stmt : stmts) {
      suffix_ = at(stmt->loc) + over(stmt->range);
      std::visit([&](const auto& node) { print(node); }, stmt->node);
    }
  }

 private:
  // What every node starts with. The lines that `inside` prints stand deeper.
  template <typename Inside>
  void line(const std::string& text, Inside inside) {
    out_ += std::string(static_cast<size_t>(depth_) * 2, ' ') + text + "\n";
    ++depth_;
    inside();
    --depth_;
  }
  void line(const std::string& text) {
    line(text, [] {});
  }
  // The same for an expression or a statement, with its place behind the text.
  template <typename Inside>
  void node(const std::string& text, Inside inside) {
    line(text + suffix_, inside);
  }
  void node(const std::string& text) {
    node(text, [] {});
  }

  void expr(const ExprPtr& e) {
    if (!e) return line("Nothing");
    suffix_ = at(e->loc) + over(e->range);
    std::visit([&](const auto& node) { print(node); }, e->node);
  }
  void exprs(const std::vector<ExprPtr>& list) {
    for (const ExprPtr& e : list) expr(e);
  }
  void named(const std::string& what, const Block& stmts) {
    line(what, [&] { block(stmts); });
  }
  void valueBlock(const std::string& what, const ValueBlock& body) {
    line(what, [&] {
      block(body.stmts);
      if (body.value) line("Value", [&] { expr(body.value); });
    });
  }

  static std::string pathTo(const std::string& module, Loc moduleLoc, const std::string& name) {
    return module.empty() ? name : std::format("{}{} . {}", module, at(moduleLoc), name);
  }

  void type(const Type& t) {
    constexpr std::string_view kinds[] = {"Named", "Array", "Tuple", "Function"};
    std::string kind(kinds[static_cast<int>(t.kind)]);
    std::string name = t.name.empty() ? "" : " " + pathTo(t.module, t.moduleLoc, t.name);
    line("Type " + kind + name + at(t.loc), [&] {
      for (const Type& arg : t.args) type(arg);
      for (const Type& result : t.returns) line("Returns", [&] { type(result); });
    });
  }
  void type(const std::optional<Type>& t) {
    if (t) type(*t);
  }
  void typeParams(const std::vector<TypeParam>& params) {
    for (const TypeParam& param : params) {
      line("TypeParam " + param.text + at(param.loc), [&] {
        for (const Path& bound : param.bounds) {
          line("Bound " + pathTo(bound.module, bound.moduleLoc, bound.text) + at(bound.loc));
        }
      });
    }
  }
  void params(const std::vector<Param>& list) {
    for (const Param& param : list) {
      line("Param " + param.name.text + at(param.name.loc), [&] { type(param.type); });
    }
  }
  void function(const Function& fn) {
    std::string flags = std::string(fn.isExtern ? " extern" : "") + (fn.hasSelf ? " self" : "");
    line("Function " + fn.name.text + flags + at(fn.name.loc), [&] {
      typeParams(fn.typeParams);
      params(fn.params);
      if (fn.returnType) line("Returns", [&] { type(*fn.returnType); });
      block(fn.body);
      if (fn.result) line("Value", [&] { expr(fn.result); });
    });
  }

  void pattern(const Pattern& p) {
    constexpr std::string_view kinds[] = {"Any", "Variable", "Literal", "Variant", "Tuple",
                                          "OneOf"};
    std::string text(kinds[static_cast<int>(p.kind)]);
    if (p.kind == Pattern::Kind::Variable || p.kind == Pattern::Kind::Variant) {
      text += " " + pathTo(p.owner, p.ownerLoc, p.name) + (p.hasParts ? " ()" : "");
    }
    line("Pattern " + text + at(p.loc), [&] {
      if (p.literal) expr(p.literal);
      for (const Pattern& part : p.parts) pattern(part);
    });
  }

  // --- Expressions ---

  void print(const IntLit& n) { node(std::format("Int {}", n.value)); }
  void print(const FloatLit& n) { node("Float " + floatToString(n.value)); }
  void print(const BoolLit& n) { node(n.value ? "Bool true" : "Bool false"); }
  void print(const CharLit& n) { node(std::format("Char {}", static_cast<int>(n.value))); }
  void print(const StringLit& n) { node("String " + n.value); }
  void print(const Interpolation& n) {
    node("Interpolation", [&] {
      for (size_t i = 0; i < n.texts.size(); ++i) {
        line("Text " + n.texts[i]);
        if (i < n.values.size()) expr(n.values[i]);
      }
    });
  }
  void print(const Name& n) {
    node("Name " + pathTo(n.module, n.moduleLoc, n.name), [&] {
      for (const Type& arg : n.typeArgs) type(arg);
    });
  }
  void print(const Unary& n) {
    node(std::format("Unary {}", spelling(n.op)), [&] { expr(n.operand); });
  }
  void print(const Binary& n) {
    node(std::format("Binary {}", spelling(n.op)), [&] {
      expr(n.left);
      expr(n.right);
    });
  }
  void print(const Call& n) {
    node("Call", [&] {
      expr(n.callee);
      exprs(n.args);
    });
  }
  void print(const Index& n) {
    node("Index", [&] {
      expr(n.object);
      expr(n.index);
    });
  }
  void print(const Slice& n) {
    node("Slice", [&] {
      expr(n.object);
      expr(n.from);
      expr(n.to);
    });
  }
  void print(const Field& n) {
    node("Field " + n.name.text, [&] { expr(n.object); });
  }
  void print(const ArrayLit& n) {
    node("Array", [&] { exprs(n.items); });
  }
  void print(const TupleLit& n) {
    node("Tuple", [&] { exprs(n.items); });
  }
  void print(const ArrayFill& n) {
    node("ArrayFill", [&] {
      expr(n.value);
      expr(n.count);
    });
  }
  void print(const Lambda& n) {
    node("Lambda", [&] { function(*n.function); });
  }
  void print(const If& n) {
    node("If", [&] {
      if (n.pattern) pattern(*n.pattern);
      expr(n.condition);
      valueBlock("Then", n.thenBlock);
      if (n.elseBlock) valueBlock("Else", *n.elseBlock);
    });
  }
  void print(const Match& n) {
    node("Match", [&] {
      expr(n.subject);
      for (const Arm& arm : n.arms) {
        line("Arm", [&] {
          pattern(arm.pattern);
          if (arm.guard) line("Guard", [&] { expr(arm.guard); });
          valueBlock("Body", arm.body);
        });
      }
    });
  }
  void print(const Try& n) {
    node("Try", [&] { expr(n.operand); });
  }

  // --- Statements ---

  void print(const ImportStmt& n) {
    std::string path;
    for (const std::string& part : n.path) path += (path.empty() ? "" : ".") + part;
    node("Import " + path + (n.hasAlias ? " as " + n.name.text : ""), [&] {
      for (const Ident& name : n.names) line("Use " + name.text + at(name.loc));
    });
  }
  void print(const LetStmt& n) {
    node("Let " + n.name.text, [&] {
      type(n.type);
      expr(n.init);
    });
  }
  void print(const LetPatternStmt& n) {
    node("LetPattern", [&] {
      pattern(n.pattern);
      type(n.type);
      expr(n.init);
      if (n.elseBlock) named("Else", *n.elseBlock);
    });
  }
  void print(const ConstStmt& n) {
    node("Const " + n.name.text, [&] {
      type(n.type);
      expr(n.init);
    });
  }
  void print(const AssignStmt& n) {
    std::string op;
    if (n.compound) op = std::format(" {}={}", spelling(n.compound->op), at(n.compound->loc));
    node("Assign" + op, [&] {
      expr(n.target);
      expr(n.value);
    });
  }
  void print(const ExprStmt& n) {
    node("Do", [&] { expr(n.expr); });
  }
  void print(const WhileStmt& n) {
    node("While", [&] {
      expr(n.condition);
      block(n.body);
    });
  }
  void print(const WhileLetStmt& n) {
    node("WhileLet", [&] {
      pattern(n.pattern);
      expr(n.value);
      block(n.body);
    });
  }
  void print(const ForStmt& n) {
    node("For " + n.name.text, [&] {
      expr(n.from);
      expr(n.to);
      block(n.body);
    });
  }
  void print(const ForEachStmt& n) {
    node("ForEach", [&] {
      if (n.index) line("Counter " + n.index->text + at(n.index->loc));
      pattern(n.item);
      expr(n.items);
      block(n.body);
    });
  }
  void print(const ReturnStmt& n) {
    node("Return", [&] {
      if (n.value) expr(n.value);
    });
  }
  void print(const BlockStmt& n) {
    node("Block", [&] { block(n.body); });
  }
  void print(const BreakStmt&) { node("Break"); }
  void print(const ContinueStmt&) { node("Continue"); }
  void print(const FnStmt& n) {
    node("Fn", [&] { function(*n.function); });
  }
  void print(const StructStmt& n) {
    node("Struct " + n.name.text, [&] {
      typeParams(n.typeParams);
      params(n.fields);
    });
  }
  void print(const EnumStmt& n) {
    node("Enum " + n.name.text, [&] {
      typeParams(n.typeParams);
      for (const EnumStmt::Variant& variant : n.variants) {
        line("Variant " + variant.name.text + at(variant.name.loc), [&] {
          for (const Type& t : variant.payload) type(t);
        });
      }
    });
  }
  void print(const ImplStmt& n) {
    node("Impl", [&] {
      typeParams(n.typeParams);
      type(n.type);
      for (const auto& fn : n.functions) function(*fn);
    });
  }
  void print(const InterfaceStmt& n) {
    node("Interface " + n.name.text, [&] {
      for (const auto& fn : n.functions) function(*fn);
    });
  }

  std::string out_;
  std::string suffix_;  // the place of the node that is about to be printed
  int depth_ = 0;
};

}  // namespace

std::string dump(const Block& program) {
  Dumper dumper;
  dumper.block(program);
  return dumper.take();
}

}  // namespace loonie::syntax
