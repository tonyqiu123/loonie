#include "parser.h"
#include "test.h"

using namespace loonie;

namespace {

// Writes an expression with every operator in parentheses, to show the shape.
std::string shape(const Expr& e) {
  if (auto* n = std::get_if<IntLit>(&e.node)) return std::to_string(n->value);
  if (auto* n = std::get_if<Name>(&e.node)) return n->name;
  if (auto* n = std::get_if<Unary>(&e.node)) {
    return "(" + std::string(spelling(n->op)) + shape(*n->operand) + ")";
  }
  if (auto* n = std::get_if<Binary>(&e.node)) {
    std::string op(spelling(n->op));
    return "(" + shape(*n->left) + " " + op + " " + shape(*n->right) + ")";
  }
  if (auto* n = std::get_if<Index>(&e.node)) {
    return shape(*n->object) + "[" + shape(*n->index) + "]";
  }
  if (auto* n = std::get_if<Field>(&e.node)) return shape(*n->object) + "." + n->name;
  if (auto* n = std::get_if<Call>(&e.node)) {
    std::string args;
    for (const auto& arg : n->args) args += (args.empty() ? "" : ", ") + shape(*arg);
    return shape(*n->callee) + "(" + args + ")";
  }
  return "?";
}

std::string shape(const std::string& code) {
  Source source{"test", code + ";"};
  Block program = parse(tokenize(source));
  return shape(*std::get<ExprStmt>(program.at(0)->node).expr);
}

std::string errorOf(const std::string& code) {
  try {
    Source source{"test", code};
    parse(tokenize(source));
  } catch (const CompileError& error) {
    return error.what();
  }
  return "no error";
}

}  // namespace

TEST(parser_follows_precedence) {
  CHECK_EQ(shape("1 + 2 * 3 - 4"), "((1 + (2 * 3)) - 4)");
  CHECK_EQ(shape("a || b && c == d < e + f * g"), "(a || (b && (c == (d < (e + (f * g))))))");
  CHECK_EQ(shape("(1 + 2) * 3"), "((1 + 2) * 3)");
}

TEST(parser_is_left_associative) {
  CHECK_EQ(shape("1 - 2 - 3"), "((1 - 2) - 3)");
  CHECK_EQ(shape("8 / 4 / 2"), "((8 / 4) / 2)");
}

TEST(parser_binds_unary_below_postfix) {
  CHECK_EQ(shape("-a.b[0] * !c(1)"), "((-a.b[0]) * (!c(1)))");
  CHECK_EQ(shape("--a"), "(-(-a))");
}

TEST(parser_chains_postfix) { CHECK_EQ(shape("a.b(1, 2)[3](4).c"), "a.b(1, 2)[3](4).c"); }

TEST(parser_reads_else_if_chains) {
  Source source{"test", "if a { } else if b { } else { c; }"};
  Block program = parse(tokenize(source));
  const auto& outer = std::get<IfStmt>(program.at(0)->node);
  const auto& inner = std::get<IfStmt>(outer.elseBlock.at(0)->node);
  CHECK_EQ(inner.elseBlock.size(), 1u);
}

TEST(parser_reads_function_types) {
  Source source{"test", "fn f(g: fn(int, [bool]) -> fn() -> int, h: fn()) { }"};
  Block program = parse(tokenize(source));
  const Function& f = *std::get<FnStmt>(program.at(0)->node).function;
  const TypeSyntax& g = f.params.at(0).type;
  CHECK(g.kind == TypeSyntax::Kind::Function);
  CHECK_EQ(g.args.size(), 2u);
  CHECK(g.args[1].kind == TypeSyntax::Kind::Array);
  CHECK(g.returns.at(0).kind == TypeSyntax::Kind::Function);
  CHECK(f.params.at(1).type.returns.empty());
  CHECK(!f.returnType);
}

TEST(parser_lets_the_repl_skip_the_last_semicolon) {
  Source source{"test", "a; b"};
  CHECK_EQ(errorOf("a; b"), "expected ';' after the expression, found end of file");
  CHECK_EQ(parse(tokenize(source), true).size(), 2u);
}

TEST(parser_limits_nesting) {
  CHECK_EQ(errorOf("x = " + std::string(5000, '(')), "this code is nested too deeply");
  CHECK_EQ(errorOf(std::string(5000, '{')), "this code is nested too deeply");
  CHECK_EQ(errorOf("let a: " + std::string(5000, '[')), "this code is nested too deeply");
  std::string sum = "1";
  for (int i = 0; i < 5000; ++i) sum += "+1";
  CHECK_EQ(errorOf(sum + ";"), "this code is nested too deeply");
}
