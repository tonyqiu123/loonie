#include "ast.h"
#include "ir/dominators.h"
#include "ir/ir.h"
#include "ir/loops.h"
#include "native/build.h"
#include "test.h"

using namespace loonie;

namespace {

std::shared_ptr<const Source> sourceOf(const std::string& text) {
  return std::make_shared<const Source>(Source{"test", text});
}

// Stands in for tests of one function: its dump after all passes.
std::string dumpOf(const std::string& text, const std::string& name) {
  auto module = native::compileToIr(sourceOf(text), {});
  for (const auto& function : module->functions) {
    if (function->name != name) continue;
    std::string out;
    for (const ir::Line& line : ir::describe(*function)) out += line.text + "\n";
    return out;
  }
  return "";
}

// if (a) { b } else { c }; d; and d jumps back to itself.
struct Diamond {
  ir::Module module;
  ir::Function* f = module.addFunction("f");
  ir::Block *a = f->addBlock(), *b = f->addBlock(), *c = f->addBlock(), *d = f->addBlock(),
            *end = f->addBlock();

  Diamond() {
    f->params = {ir::Ty::Bool};
    auto* condition = f->append(a, ir::Op::Param, ir::Ty::Bool);
    f->append(a, ir::Op::Branch, ir::Ty::Void, {condition});
    ir::connect(a, b);
    ir::connect(a, c);
    f->append(b, ir::Op::Jump, ir::Ty::Void);
    ir::connect(b, d);
    f->append(c, ir::Op::Jump, ir::Ty::Void);
    ir::connect(c, d);
    f->append(d, ir::Op::Branch, ir::Ty::Void, {condition});
    ir::connect(d, d);
    ir::connect(d, end);
    f->append(end, ir::Op::Return, ir::Ty::Void);
    f->removeUnreachable();
  }
};

}  // namespace

TEST(ir_dominators_of_a_diamond) {
  Diamond g;
  ir::Dominators dominators(*g.f);
  CHECK(dominators.immediate(g.d) == g.a);
  CHECK(dominators.dominates(g.a, g.end));
  CHECK(dominators.dominates(g.d, g.end));
  CHECK(!dominators.dominates(g.b, g.d));
  CHECK_EQ(dominators.frontier(g.b).size(), 1u);
  CHECK(dominators.frontier(g.b)[0] == g.d);
  CHECK(dominators.frontier(g.d)[0] == g.d);  // a loop header is in its own frontier
}

TEST(ir_loops_nest) {
  auto module = native::compileToIr(
      sourceOf("let n = 0; for i in 0..9 { n = n + 1; for j in 0..i { n = n + j; } } print(n);"),
      {});
  const ir::Function& script = *module->functions[module->entry];
  ir::Loops loops(script, ir::Dominators(script));
  CHECK_EQ(loops.all().size(), 2u);
  CHECK_EQ(loops.all()[0]->depth, 2);
  CHECK_EQ(loops.all()[1]->depth, 1);
  CHECK(loops.contains(loops.all()[1].get(), loops.all()[0]->header));
  CHECK_EQ(loops.depth(script.entry()), 0);
}

TEST(ir_verifier_accepts_good_code) {
  Diamond g;
  CHECK_EQ(ir::verify(g.module), "");
}

TEST(ir_verifier_finds_a_use_that_is_not_dominated) {
  Diamond g;
  auto* one = g.f->create(ir::Op::Const, ir::Ty::I64, {}, 1);
  one->block = g.b;
  g.b->instrs.insert(g.b->instrs.begin(), one);
  auto* sum = g.f->create(ir::Op::Neg, ir::Ty::I64, {one});
  sum->block = g.d;
  g.d->instrs.insert(g.d->instrs.begin(), sum);
  CHECK(ir::verify(g.module).ends_with("does not dominate this use"));
}

TEST(ir_verifier_finds_a_wrong_type) {
  Diamond g;
  auto* condition = g.a->instrs[0];
  auto* wrong = g.f->create(ir::Op::Neg, ir::Ty::I64, {condition});
  wrong->block = g.d;
  g.d->instrs.insert(g.d->instrs.begin(), wrong);
  CHECK(ir::verify(g.module).ends_with("operand type"));
}

TEST(ir_verifier_finds_a_broken_edge) {
  Diamond g;
  g.d->preds.pop_back();
  CHECK(ir::verify(g.module) != "");
}

TEST(ir_mem2reg_puts_one_phi_where_values_meet) {
  std::string dump = dumpOf(
      "fn f(a: int) -> int { let x = 1; if a > 0 { x = 2; } return x; } print(f(1));", "f");
  CHECK(dump.find("local") == std::string::npos);
  CHECK(dump.find("= phi ") != std::string::npos);
  CHECK(dump.find("= phi ") == dump.rfind("= phi "));
}

TEST(ir_mem2reg_makes_no_phi_for_a_dead_variable) {
  // x is never read after the if, so nothing has to be merged.
  std::string dump = dumpOf(
      "fn f(a: int) -> int { let x = 1; if a > 0 { x = 2; } return a; } print(f(1));", "f");
  CHECK(dump.find("phi") == std::string::npos);
}

TEST(ir_unsupported_features_are_refused) {
  try {
    native::compileToIr(sourceOf("let a = [1]; print(a[0]);"), {});
    CHECK(false);
  } catch (const CompileError& error) {
    CHECK(std::string(error.what()).ends_with("not supported by the native backend yet"));
  }
}
