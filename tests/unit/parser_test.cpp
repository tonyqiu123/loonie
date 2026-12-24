#include "syntax/parser.h"
#include "test.h"

#include <format>

using namespace loonie;
using namespace loonie::syntax;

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
  if (auto* n = std::get_if<Field>(&e.node)) return shape(*n->object) + "." + n->name.text;
  if (auto* n = std::get_if<Call>(&e.node)) {
    std::string args;
    for (const auto& arg : n->args) args += (args.empty() ? "" : ", ") + shape(*arg);
    return shape(*n->callee) + "(" + args + ")";
  }
  return "?";
}

Block parsed(const Source& source, Diagnostics& diagnostics) {
  return parse(tokenize(source, diagnostics), diagnostics);
}

Block parsed(const std::string& code) {
  Source source{"test", code};
  Diagnostics diagnostics;
  return parsed(source, diagnostics);
}

std::string shape(const std::string& code) {
  Block program = parsed(code + ";");
  return shape(*std::get<ExprStmt>(program.at(0)->node).expr);
}

std::string errorOf(const std::string& code) {
  Source source{"test", code};
  Diagnostics diagnostics;
  parsed(source, diagnostics);
  std::string all;
  for (const Diagnostic& d : diagnostics.take()) all += (all.empty() ? "" : " | ") + d.message;
  return all.empty() ? "no error" : all;
}

}  // namespace

TEST(parser_follows_precedence) {
  CHECK_EQ(shape("1 + 2 * 3 - 4"), "((1 + (2 * 3)) - 4)");
  CHECK_EQ(shape("a || b && c == d < e + f * g"), "(a || (b && (c == (d < (e + (f * g))))))");
  CHECK_EQ(shape("(1 + 2) * 3"), "((1 + 2) * 3)");
}

TEST(parser_binds_bit_operators_tighter_than_comparisons) {
  CHECK_EQ(shape("a | b ^ c & d == e"), "((a | (b ^ (c & d))) == e)");
  CHECK_EQ(shape("a << b + c & d"), "((a << (b + c)) & d)");
  CHECK_EQ(shape("~a * -b"), "((~a) * (-b))");
}

TEST(parser_tells_type_arguments_from_comparisons) {
  auto isCall = [](const std::string& code) {
    Block program = parsed(code);
    return std::holds_alternative<Call>(std::get<ExprStmt>(program.at(0)->node).expr->node);
  };
  CHECK(isCall("f<int>(1);"));
  CHECK(isCall("f<[int], fn(A<B>) -> C<D<E>>>(1);"));
  CHECK(!isCall("a < b > 1;"));
  CHECK_EQ(shape("a < b && c > d"), "((a < b) && (c > d))");
  CHECK_EQ(shape("(a < b) == c > (d)"), "((a < b) == (c > d))");
  CHECK_EQ(shape("f(a < b, c > d)"), "f((a < b), (c > d))");
  CHECK_EQ(shape("a < (b) >> c"), "(a < (b >> c))");
}

TEST(parser_splits_the_symbols_that_close_types) {
  CHECK_EQ(errorOf("let a: A<B<C<int>>>= 1; let b: A<int>= 2; a >>= b; a >= b;"), "no error");
  CHECK_EQ(errorOf("let a: A<int>>= 1;"), "expected '=' in the let statement, found '>='");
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
  Block program = parsed("if a { } else if b { } else { c; }");
  auto ifIn = [](const StmtPtr& stmt) -> const If& {
    return std::get<If>(std::get<ExprStmt>(stmt->node).expr->node);
  };
  const If& inner = ifIn(ifIn(program.at(0)).elseBlock->stmts.at(0));
  CHECK_EQ(inner.elseBlock->stmts.size(), 1u);
}

TEST(parser_finds_the_value_of_a_block) {
  Block program = parsed("x = if a { f(); 1 } else if b { 2 } else { return; };");
  const auto& outer = std::get<If>(std::get<AssignStmt>(program.at(0)->node).value->node);
  CHECK_EQ(outer.thenBlock.stmts.size(), 1u);
  CHECK(outer.thenBlock.value != nullptr);
  CHECK(outer.elseBlock->stmts.empty());
  const auto& inner = std::get<If>(outer.elseBlock->value->node);
  CHECK(inner.elseBlock->value == nullptr);
}

TEST(parser_reads_function_types) {
  Block program = parsed("fn f(g: fn(int, [bool]) -> fn() -> int, h: fn()) { }");
  const Function& f = *std::get<FnStmt>(program.at(0)->node).function;
  const syntax::Type& g = *f.params.at(0).type;
  CHECK(g.kind == syntax::Type::Kind::Function);
  CHECK_EQ(g.args.size(), 2u);
  CHECK(g.args[1].kind == syntax::Type::Kind::Array);
  CHECK(g.returns.at(0).kind == syntax::Type::Kind::Function);
  CHECK(f.params.at(1).type->returns.empty());
  CHECK(!f.returnType);
}

TEST(parser_tells_patterns_from_names) {
  auto kind = [](const std::string& pattern) {
    Block program = parsed("match x { " + pattern + " => {} }");
    const auto& statement = std::get<ExprStmt>(program.at(0)->node);
    return std::get<Match>(statement.expr->node).arms.at(0).pattern.kind;
  };
  CHECK(kind("_") == Pattern::Kind::Any);
  CHECK(kind("other") == Pattern::Kind::Variable);
  CHECK(kind("None") == Pattern::Kind::Variant);
  CHECK(kind("Shape.Circle(_)") == Pattern::Kind::Variant);
  CHECK(kind("-1") == Pattern::Kind::Literal);
  CHECK(kind("'a' | 'b'") == Pattern::Kind::OneOf);
}

TEST(parser_tells_let_with_a_pattern_from_a_plain_let) {
  auto isPattern = [](const std::string& code) {
    return std::holds_alternative<LetPatternStmt>(parsed(code).at(0)->node);
  };
  CHECK(!isPattern("let a = b;"));
  CHECK(!isPattern("let A = b;"));
  CHECK(isPattern("let A = b else { return; };"));
  CHECK(isPattern("let (a, b) = c;"));
  CHECK(isPattern("let A(c) = b else { return; };"));
  CHECK(isPattern("let A.B = c else { return; };"));
}

TEST(parser_lets_the_repl_skip_the_last_semicolon) {
  Source source{"test", "a; b"};
  CHECK_EQ(errorOf("a; b"), "expected ';' after the expression, found end of file");
  Diagnostics diagnostics;
  CHECK_EQ(parseReplInput(tokenize(source, diagnostics), {}, diagnostics).size(), 2u);
  CHECK(diagnostics.empty());
}

TEST(parser_limits_nesting) {
  CHECK_EQ(errorOf("x = " + std::string(5000, '(')), "this code is nested too deeply");
  CHECK_EQ(errorOf(std::string(5000, '{')), "this code is nested too deeply");
  CHECK_EQ(errorOf("let a: " + std::string(5000, '[')), "this code is nested too deeply");
  std::string sum = "1";
  for (int i = 0; i < 5000; ++i) sum += "+1";
  CHECK_EQ(errorOf(sum + ";"), "this code is nested too deeply");
}

TEST(parser_goes_on_with_the_next_statement) {
  CHECK_EQ(errorOf("let a = ; let b = 1; fn f( { x; } let c = );"),
           "expected an expression, found ';' | expected a name here, found '{' | "
           "expected an expression, found ')'");
  CHECK_EQ(errorOf("struct P { x int } let a = 1;"),
           "expected ':' and a type after 'x', found 'int'");
  CHECK_EQ(errorOf("f(fn(x: ) { return; }, 1); a;"), "expected a type, found ')'");
  CHECK_EQ(errorOf("a; } b;"), "this '}' closes nothing");
}

TEST(parser_reports_unclosed_blocks_once) {
  CHECK_EQ(errorOf("{ { { a;"), "expected '}' to close the block, found end of file");
}

TEST(parser_knows_where_things_start_and_end) {
  Block program = parsed("let a =\n  f(1, x[2]) + -b.c;");
  auto range = [](const Range& r) {
    return std::format("{}:{}-{}:{}", r.begin.line, r.begin.column, r.end.line, r.end.column);
  };
  const Stmt& let = *program.at(0);
  CHECK_EQ(range(let.range), "1:1-2:21");
  const Expr& sum = *std::get<LetStmt>(let.node).init;
  CHECK_EQ(range(sum.range), "2:3-2:20");
  const auto& [op, left, right] = std::get<Binary>(sum.node);
  CHECK_EQ(range(left->range), "2:3-2:13");
  CHECK_EQ(range(std::get<Call>(left->node).args.at(1)->range), "2:8-2:12");
  CHECK_EQ(range(right->range), "2:16-2:20");
}
