#include <algorithm>
#include <iostream>
#include <iterator>
#include <set>
#include <sstream>
#include <stdexcept>
#include <tuple>

#include "ir/dominators.h"
#include "ir/ir.h"
#include "ir/loops.h"
#include "native/build.h"
#include "native/coalesce.h"
#include "native/dead_moves.h"
#include "native/emit.h"
#include "native/regalloc.h"
#include "native/select.h"
#include "opt/pipeline.h"
#include "opt/strength.h"
#include "test.h"
#include "tree.h"

using namespace loonie;

namespace {

struct Compiled {
  Session session{{}, std::cout};
  std::unique_ptr<ir::Module> module;

  explicit Compiled(const std::string& text, const native::BuildOptions& options = {})
      : module(native::compileToIr(session, session.add("test", text), options)) {}
};

// Stands in for tests of one function: its dump after all passes.
std::string dumpOf(const std::string& text, const std::string& name,
                   const native::BuildOptions& options = {}) {
  Compiled compiled(text, options);
  for (const auto& function : compiled.module->functions) {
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
  Compiled compiled(
      "let n = 0; for i in 0..9 { n = n + 1; for j in 0..i { n = n + j; } } print(n);");
  const ir::Function& script = *compiled.module->functions[compiled.module->entry];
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
  // Without the call, the phi would become a select.
  std::string dump = dumpOf(
      "fn f(a: int) -> int { let x = 1; if a > 0 { x = 2; print(a); } return x; } print(f(1));",
      "f");
  CHECK(dump.find("local") == std::string::npos);
  CHECK(dump.find("= phi ") != std::string::npos);
  CHECK(dump.find("= phi ") == dump.rfind("= phi "));
}

TEST(ir_mem2reg_makes_no_phi_for_a_dead_variable) {
  // x is never read after the if, so nothing has to be merged.
  std::string dump = dumpOf(
      "fn f(a: int) -> int { let x = 1; if a > 0 { x = 2; print(a); } return a; } print(f(1));",
      "f");
  CHECK(dump.find("phi") == std::string::npos);
}

namespace {
size_t count(const std::string& text, std::string_view word) {
  size_t n = 0;
  for (size_t at = 0; (at = text.find(word, at)) != std::string::npos; ++at) ++n;
  return n;
}
}  // namespace

namespace {
// The function f after some passes only, and without what nobody uses.
std::string dumpAfter(std::set<std::string> passes, const std::string& text) {
  passes.insert("dce");
  native::BuildOptions options;
  options.passes.verify = true;
  std::ranges::set_difference(
      opt::passNames(), passes,
      std::inserter(options.passes.disabled, options.passes.disabled.end()));
  Session session({}, std::cout);
  auto module = native::compileToIr(session, session.add("test", text), options);
  for (const auto& function : module->functions) {
    if (function->name != "f") continue;
    std::string out;
    for (const ir::Line& line : ir::describe(*function)) out += line.text + "\n";
    return out;
  }
  throw std::runtime_error("there is no function f");
}

std::string numbered(const std::string& function) {
  return dumpAfter({"gvn"}, "struct P { x: int, y: int } fn change(p: P) { p.x = 7; } " + function);
}
}  // namespace

TEST(gvn_calculates_once) {
  std::string dump = numbered("fn f(a: int, b: int) -> int { return a * b ^ (b * a + 1); }");
  CHECK_EQ(count(dump, "= mul "), 1u);
  // What only one of two ways calculates is not there on the other one.
  dump = numbered("fn f(a: int, b: int) -> int { if a > b { print(a * b); } return a * b; }");
  CHECK_EQ(count(dump, "= mul "), 2u);
  // But what comes in front of both is.
  dump = numbered("fn f(a: int, b: int) -> int { let c = a * b; if a > b { print(a * b); }"
                  " return a * b - c / 2; }");
  CHECK_EQ(count(dump, "= mul "), 1u);
}

TEST(gvn_reads_memory_once) {
  auto reads = [](const std::string& body) {
    return count(numbered("fn f(p: P, q: P) -> int { " + body + " }"), "= field.get P.x");
  };
  CHECK_EQ(reads("return p.x * 3 ^ p.x;"), 1u);
  CHECK_EQ(reads("p.x = q.y; return p.x;"), 0u);               // it was just written
  CHECK_EQ(reads("let a = p.x; p.y = 1; return a * 3 ^ p.x;"), 1u);  // another field
  // Both could be the same object, and a function can write to all it gets.
  CHECK_EQ(reads("let a = p.x; q.x = 1; return a ^ p.x;"), 2u);
  CHECK_EQ(reads("let a = p.x; change(q); return a ^ p.x;"), 2u);
  // The first round reads what was there before the loop, the second one does not.
  CHECK_EQ(reads("let a = p.x; for i in 0..9 { a = a * 3 ^ p.x; q.x = i; } return a;"), 2u);
  CHECK_EQ(reads("let a = p.x; for i in 0..9 { a = a * 3 ^ p.x; q.y = i; } return a;"), 1u);
  // One of two ways writes.
  CHECK_EQ(reads("let a = p.x; if a > 3 { q.x = 1; } return a ^ p.x;"), 2u);
}

TEST(gvn_checks_once) {
  auto checks = [](const std::string& body, const std::string& check) {
    return count(numbered("fn f(xs: [int], i: int) -> int { " + body + " }"), "= check." + check);
  };
  CHECK_EQ(checks("return xs[i] ^ xs[i] * 3;", "index"), 1u);
  CHECK_EQ(checks("let a = xs[i]; xs[i] = 4; return a ^ xs[i];", "index"), 1u);
  CHECK_EQ(checks("let a = xs[i]; pop(xs); return a ^ xs[i];", "index"), 2u);  // it is shorter now
  CHECK_EQ(checks("return 100 / i ^ 101 % i;", "nonzero"), 1u);
  CHECK_EQ(checks("if i != 0 { return 100 / i; } return 0;", "nonzero"), 0u);
  CHECK_EQ(checks("if i == 0 { return 100 / i; } return 0;", "nonzero"), 1u);
  CHECK_EQ(checks("if i != 1 { return 100 / i; } return 0;", "nonzero"), 1u);
}

// x would only change if it had changed before. A pass that needs a proof for each step in turn
// cannot see that, one that believes it until something speaks against it can.
TEST(sccp_constant_in_a_loop) {
  std::string text = "fn f(n: int) -> int { let x = 1; for i in 0..n { if x != 1 { x = i; } }"
                     " return x; }";
  auto returnsPhi = [](const std::string& dump) { return count(dump, "= phi ") > 1; };
  CHECK(returnsPhi(dumpAfter({"gvn", "simplify-cfg"}, text)));
  std::string dump = dumpAfter({"sccp", "simplify-cfg"}, text);
  CHECK(!returnsPhi(dump));  // only i is left
  CHECK_EQ(count(dump, "branch "), count(dumpAfter({"simplify-cfg"}, "fn f(n: int) -> int {"
                                                   " for i in 0..n { } return 1; }"), "branch "));
}

TEST(sccp_follows_only_ways_that_are_taken) {
  auto after = [](const std::string& body) {
    return dumpAfter({"sccp", "simplify-cfg"}, "fn f(n: int) -> int { " + body + " }");
  };
  std::string dump = after("let a = 6; let b = 1; if a * 7 == 42 { b = 2; } else { b = n; }"
                           " return b * 10;");
  CHECK_EQ(count(dump, "branch "), 0u);
  CHECK_EQ(count(dump, "= const 20"), 1u);
  // Both ways lead to the same number, whichever is taken.
  dump = after("let b = 0; if n > 3 { b = 2; print(n); } else { b = 1 + 1; } return b * 10;");
  CHECK_EQ(count(dump, "branch "), 1u);
  CHECK_EQ(count(dump, "= const 20"), 1u);
  dump = after("let b = 0; if n > 3 { b = 2; print(n); } else { b = 3; } return b * 10;");
  CHECK_EQ(count(dump, "= mul "), 1u);
}

// The error has to come when the program runs, and only if it gets there.
TEST(sccp_leaves_checks_that_fail) {
  std::string dump = dumpAfter({"sccp", "simplify-cfg"},
                               "fn f(n: int) -> int { let zero = 0; if n > 3 { return 5 / zero; }"
                               " return 5 / (zero + 5); }");
  CHECK_EQ(count(dump, "= check.nonzero "), 1u);
  CHECK_EQ(count(dump, "= const 1\n"), 1u);
}

namespace {
// The function f before it gets real registers.
native::MFunction selected(const std::string& text, const native::Target& target,
                           const native::BuildOptions& options = {}) {
  Compiled compiled(text, options);
  for (const auto& function : compiled.module->functions) {
    if (function->name != "f") continue;
    native::MFunction out = native::select(*function, target);
    out.source = nullptr;  // it is gone after this
    return out;
  }
  throw std::runtime_error("there is no function f");
}
}  // namespace

namespace {
constexpr const char* kPoints = R"(
struct Point { x: int, y: int }
fn add(a: Point, b: Point) -> Point { return Point(a.x + b.x, a.y + b.y); }
fn choose(first: bool, a: Point, b: Point) -> Point { if first { return a; } return b; }
)";

bool allocates(const std::string& body) {
  std::string dump = dumpOf(kPoints + body, "f");
  if (dump.empty()) throw std::runtime_error("there is no function f");
  return dump.find("new.") != std::string::npos;
}
}  // namespace

namespace {
// What is in a register if only numbers are moved and added up.
int64_t valueOf(native::Reg reg, const std::vector<native::MInstr>& instrs) {
  auto found = std::ranges::find(instrs, reg, &native::MInstr::def);
  if (found == instrs.end()) throw std::runtime_error("nothing writes this register");
  if (found->op == native::MOp::MoveImm) return found->imm;
  if (found->op != native::MOp::Add) throw std::runtime_error("not a sum");
  return valueOf(found->a, instrs) +
         (found->b == native::kNoReg ? found->imm : valueOf(found->b, instrs));
}
}  // namespace

// Item number 5 + -2, for everything that has an address like this. Constants are added up long
// before, but a late pass can leave such a sum. A part can be in a register or in the address.
TEST(select_adds_up_a_constant_index) {
  using ir::Op;
  using ir::Ty;
  TypeTable types;
  for (const native::Target& target : {native::arm64(native::Target::System::Linux),
                                       native::x64(native::Target::System::Linux)}) {
    for (Op op : {Op::ItemGet, Op::ItemSet, Op::StringByte, Op::BytesGet}) {
      for (Ty ty : {Ty::I64, Ty::I64x2}) {
        bool isPair = ty == Ty::I64x2, isString = op == Op::StringByte || op == Op::BytesGet;
        if (isPair && isString) continue;
        ir::Function f;
        f.params = {Ty::Ref};
        f.result = Ty::I64;
        ir::Block* b = f.addBlock();
        ir::Instr* object = f.append(b, Op::Param, Ty::Ref);
        ir::Instr* data = f.append(b, isString ? Op::StringData : Op::ArrayData, Ty::I64, {object});
        ir::Instr* five = f.append(b, Op::Const, Ty::I64, {}, 5);
        ir::Instr* back = f.append(b, Op::Const, Ty::I64, {}, -2);
        ir::Instr* index = f.append(b, Op::Add, Ty::I64, {five, back});
        ir::Instr* access;
        if (op == Op::ItemSet) {
          ir::Instr* value = isPair ? f.append(b, Op::Pair, ty, {five, back}) : five;
          access = f.append(b, op, Ty::Void, {object, data, index, value});
        } else {
          access = f.append(b, op, op == Op::BytesGet ? Ty::Bytes : ty, {object, data, index});
        }
        access->type = types.intType;
        // Without a use, there would be no load.
        ir::Instr* result = access;
        if (op == Op::ItemSet) result = five;
        if (op == Op::ItemGet && isPair) result = f.append(b, Op::AddHalves, Ty::I64, {access});
        if (op == Op::BytesGet) result = f.append(b, Op::BytesCount, Ty::I64, {access});
        f.append(b, Op::Return, Ty::Void, {result});

        const native::MFunction out = native::select(f, target);
        const auto& instrs = out.blocks[0].instrs;
        // Only this one keeps the object alive.
        auto found = std::ranges::find_if(
            instrs, [](const native::MInstr& instr) { return !instr.keepAlive.empty(); });
        CHECK(found != instrs.end());
        if (found == instrs.end()) continue;
        int64_t size = isString ? 1 : 8;
        CHECK_EQ(found->imm % size, 0);
        int64_t inRegister = found->b == native::kNoReg ? 0 : valueOf(found->b, instrs);
        CHECK_EQ(inRegister + found->imm / size, 3);
      }
    }
  }
}

// It would have to leave one of them out.
TEST(arm64_refuses_an_address_with_an_index_and_a_constant) {
  using native::MOp;
  native::Target target = native::arm64(native::Target::System::Linux);
  for (MOp op : {MOp::Load, MOp::Store, MOp::LoadByte, MOp::StoreByte, MOp::LoadBytes}) {
    for (int64_t imm : {0, 8}) {
      ir::Function source;
      native::MFunction f;
      f.source = &source;
      f.symbol = "f";
      f.blocks.resize(1);
      native::Reg value = op == MOp::LoadBytes ? native::kFirstFloat : 2;
      f.blocks[0].instrs = {{.op = op, .def = value, .a = 0, .b = 1, .c = value, .imm = imm},
                            {.op = MOp::Return}};
      bool isRefused = false;
      try {
        native::emitArm64(f, target);
      } catch (const std::logic_error&) {
        isRefused = true;
      }
      CHECK_EQ(isRefused, imm != 0);
    }
  }
}

TEST(scalars_changed_object) {
  CHECK(!allocates("fn f(n: int) -> int { let p = Point(n, 1);"
                   " for i in 0..n { if i % 3 == 0 { p.x += i; } else { p.y = p.x; } }"
                   " return p.x + p.y; }"));
}

TEST(scalars_merged_object) {
  CHECK(!allocates("fn f(n: int) -> int { let p = Point(0, 1);"
                   " for i in 0..n { p = add(p, Point(i, p.x)); } return p.y; }"));
  CHECK(!allocates("fn f(n: int) -> int {"
                   " let o = match n { 5 => None, _ => Some(n) }; return o.or(7); }"));
}

TEST(scalars_object_inside_an_object) {
  CHECK(!allocates("fn f(n: int) -> int { let o = Some(Point(n, 2)); let total = 0;"
                   " if let Some(p) = o { total = p.x + p.y; } return total; }"));
}

TEST(scalars_shared_variable) {
  CHECK(!allocates("fn f(n: int) -> int { let count = n;"
                   " let add = fn(by: int) { count += by; }; add(2); add(3); return count; }"));
}

// These have to stay objects: somebody else can see them, or a change through one name
// has to be seen through another.
TEST(scalars_object_that_escapes) {
  CHECK(allocates("fn f(n: int) -> Point { return Point(n, n); }"));
  CHECK(allocates("fn f(n: int) { print(Point(n, n)); }"));
  CHECK(allocates("fn f(all: [Point], n: int) { let p = Point(n, n); p.x = 5; push(all, p); }"));
  CHECK(allocates("fn f(n: int) -> int { let a = Point(n, 0); let b = Point(0, n);"
                  " let c = choose(n > 2, a, b); c.x = 9; return a.x; }"));
}

// A struct is always there, so its field can be read in front of the loop, even if only some
// rounds need it. Not if the loop changes the field.
TEST(licm_field_that_some_rounds_read) {
  auto isReadFirst = [](const std::string& otherwise) {
    std::string dump = dumpOf(
        kPoints + ("fn f(p: Point, n: int) -> int { let sum = 0; for i in 0..n {"
                   " if i % 3 == 0 { sum += p.x; } else { " + otherwise + " } } return sum; }"),
        "f");
    return dump.find("field.get") < dump.find("= phi ");
  };
  CHECK(isReadFirst("sum += 1;"));
  CHECK(isReadFirst("p.y = i;"));
  CHECK(!isReadFirst("p.x = i;"));
}

// The call in `apply` becomes the body of the lambda, and then nobody needs the function.
TEST(inline_leaves_no_code_for_a_lambda) {
  Compiled compiled("fn apply(f: fn(int) -> int, x: int) -> int { return f(x); }"
                    "for i in 0..9 { print(apply(fn(n: int) -> int { return n * i; }, i)); }");
  int used = 0;
  for (const auto& function : compiled.module->functions) used += function->isUsed;
  CHECK_EQ(used, 1);
}

namespace {
// How many checks of this kind, or of any, are left in a function with this body.
size_t checksIn(const std::string& body, const std::string& kind = "") {
  std::string dump = dumpOf("fn f(xs: [int], s: string, n: int) -> int { let r = 0; " + body +
                            " return r; } for i in 0..9 { print(f([i], str(i), i)); }", "f");
  if (dump.empty()) throw std::runtime_error("there is no function f");
  size_t count = 0;
  for (size_t at = 0; (at = dump.find("= check." + kind, at)) != dump.npos; ++at) ++count;
  return count;
}
}  // namespace

TEST(checks_that_cannot_fail) {
  for (std::string body : {
           "for i in 0..len(xs) { r += xs[i]; }",
           "let i = len(xs) - 1; while i >= 0 { r += xs[i]; i -= 1; }",
           "for i in 0..len(xs) { for j in 0..i { r += xs[j]; } }",
           "for i in 1..len(xs) { r += xs[i - 1]; }",
           "for i in 0..len(xs) - 1 { r += xs[i + 1]; }",
           "if n >= 0 && n < len(xs) { r = xs[n]; }",
           "if len(xs) > 2 { r = xs[2]; }",
           "if n >= 0 { r = xs[n % len(xs)]; }",  // only the one for a length of 0 is left
           "for i in 0..len(xs) { r += xs[len(xs) - 1 - i]; }",
           "for i in 0..len(xs) / 2 { r += xs[i] - xs[len(xs) - i - 1]; }",
           "let i = 0; let j = len(xs) - 1; while i < j { r += xs[i] * xs[j]; i += 1; j -= 1; }",
       }) {
    bool isRemainder = body.find('%') != body.npos;
    CHECK_EQ(checksIn(body), isRemainder ? 1u : 0u);
  }
}

// A binary search with this way to find the middle.
static std::string search(const std::string& middle) {
  return "let low = 0; let high = len(xs); while low < high { let mid = " + middle + ";"
         " if xs[mid] < n { low = mid + 1; } else { high = mid; } } r = low;";
}
TEST(checks_in_a_binary_search) {
  for (std::string middle : {"low + (high - low) / 2", "(low + high) / 2", "(high - low) / 2 + low",
                             "low + (high - low >> 1)", "high + low >>> 1"}) {
    CHECK_EQ(checksIn(search(middle)), 0u);
  }
  CHECK_EQ(checksIn("let low = 0; let high = len(xs) - 1; while low <= high {"
                    " let mid = (low + high) / 2; if xs[mid] == n { return mid; }"
                    " if xs[mid] < n { low = mid + 1; } else { high = mid - 1; } }"), 0u);
  for (std::string middle : {"low + (high - low + 1) / 2", "(low + high + 1) / 2", "high - 1 + low",
                             "(high - low) / 2 - low", "(low + high) / -2", "high"}) {
    CHECK_EQ(checksIn(search(middle), "index"), 1u);
  }
}

TEST(checks_that_have_to_stay) {
  for (std::string body : {
           "r = xs[n];",
           "if n < len(xs) { r = xs[n]; }",             // it could be negative
           "if n >= 0 { r = xs[n]; }",
           "for i in 0..n { r += xs[i]; }",             // n could be too large
           "for i in n..len(xs) { r += xs[i]; }",       // or negative
           "for i in 0..len(xs) { r += xs[i + 1]; }",   // one too far in the last round
           "for i in 0..len(xs) { r += xs[i - 1]; }",   // and in the first
           "if n >= 0 && n <= len(xs) { r = xs[n]; }",
           "if n + 1 < len(xs) && n >= 0 { r = xs[n + 1]; }",  // n + 1 can wrap around
           "if n >= 0 && n < len(s) { r = xs[n]; }",    // the length of something else
           "let i = 0; while i < len(xs) { i += n; r += xs[i]; }",
           "if n >= 0 && n < len(xs) { pop(xs); r = xs[n]; }",  // no longer true
           "for i in 0..len(xs) { r += xs[len(xs) - i]; }",
           "for i in 0..n { r += xs[len(xs) - 1 - i]; }",
           "for i in n..len(xs) { r += xs[len(xs) - 1 - i]; }",
           "if n < len(xs) { r = xs[n + (len(xs) - n) / 2]; }",             // n could be negative
           "if n >= 0 && n <= len(xs) { r = xs[n + (len(xs) - n) / 2]; }",  // or the length
           "let i = 0; let j = len(xs); while i < j { r += xs[j]; i += 1; j -= 1; }",
       }) {
    CHECK_EQ(checksIn(body, "index"), 1u);
  }
}

// From where the loop begins, nothing reads the length from memory. It goes back there behind the
// loop, and before the array grows.
TEST(lengths_stay_in_registers) {
  auto lengthsIn = [](const std::string& body) {
    std::string dump = dumpAfter({"array-lengths"},
        "fn f(xs: [int], ys: [int], n: int) -> int { let zs: [int] = []; let sum = 0; " + body +
        " return sum; }");
    return count(dump.substr(dump.find("= phi ")), "array.len ");
  };
  CHECK_EQ(lengthsIn("for i in 0..n { push(zs, i); }"), 0u);
  CHECK_EQ(lengthsIn("for i in 0..n { push(xs, i); }"), 0u);
  CHECK_EQ(lengthsIn("for i in 0..n { if i % 3 == 0 { push(zs, i); } sum += len(xs); }"), 0u);
  // A new array cannot have a second name yet.
  CHECK_EQ(lengthsIn("for i in 0..n { push(zs, i); if len(ys) > i { sum += 1; } }"), 0u);
  // These can be the same array.
  CHECK(lengthsIn("for i in 0..n { push(xs, i); sum += len(ys); }") > 0);
  // The function can change it.
  CHECK(lengthsIn("for i in 0..n { push(xs, i); f(xs, ys, 1); sum += len(xs); }") > 0);
}

namespace {
// A second version of the loop would have more of everything.
const native::BuildOptions kNoVectors{.passes = {.disabled = {"vector-loops"}}};

int selectsIn(const std::string& body) {
  std::string dump = dumpOf("fn f(xs: [int], x: int, y: int) -> int { let r = x; " + body +
                            " return r; } for i in 0..9 { print(f([i], i, i)); }", "f", kNoVectors);
  int count = 0;
  for (size_t at = 0; (at = dump.find("= select ", at)) != dump.npos; ++at) ++count;
  return count;
}
}  // namespace

TEST(selects_small_choices) {
  CHECK_EQ(selectsIn("if x < y { r = y; }"), 1);
  CHECK_EQ(selectsIn("if x < y { r = y + 1; } else { r = y - 1; }"), 1);
  CHECK_EQ(selectsIn("let s = y; if x < y { r = y; s = x; } r = r * 3 + s;"), 2);
}

// These branches nearly always go the same way.
TEST(selects_nothing_that_the_next_round_compares) {
  CHECK_EQ(selectsIn("for v in xs { if v > r { r = v; } }"), 0);
  CHECK_EQ(selectsIn("for v in xs { r += 1; if r == y { r = 0; } }"), 0);
  CHECK_EQ(selectsIn("for v in xs { if v > y { r += 1; } }"), 1);
  CHECK_EQ(selectsIn("for v in xs { let w = v; if v > y { w = y; } r += w; }"), 1);
}

TEST(selects_nothing_that_could_fail_or_be_seen) {
  CHECK_EQ(selectsIn("if x != 0 { r = y / x; }"), 0);
  CHECK_EQ(selectsIn("if x < len(xs) { r = xs[x]; }"), 0);
  CHECK_EQ(selectsIn("if x < y { xs[0] = y; }"), 0);
}

TEST(selects_nothing_that_takes_long) {
  CHECK_EQ(selectsIn("if x < y { r = (x + y) ^ (x - y) ^ 5; }"), 0);
  CHECK_EQ(selectsIn("if x < y { r = x * y; }"), 0);
}

namespace {
bool makesStrings(const std::string& text) {
  std::string dump = dumpOf(text, "f");
  if (dump.empty()) throw std::runtime_error("there is no function f");
  return dump.find("StringConcat") != std::string::npos;
}
}  // namespace

TEST(strings_built_in_a_loop) {
  CHECK(!makesStrings("fn f(n: int) -> string { let t = \"\"; for i in 0..n { t = t + str(i); }"
                      " return t; }"));
  CHECK(!makesStrings("fn f(n: int) -> string { let t = \"\"; for i in 0..n {"
                      " for j in 0..i { if i == j { continue; } t += f\"{i},{j} \"; }"
                      " t += \"-\"; if len(t) > 90 { break; } } return t; }"));
  CHECK(!makesStrings("fn f(out: [string], n: int) { let t = \"\"; for i in 0..n {"
                      " if i % 9 == 0 { push(out, t); t = \"\"; } else { t += str(i); } } }"));
}

// The length before and after an append are never needed at the same time, so no round has to
// copy one to the other.
TEST(strings_append_without_a_copy) {
  for (const native::Target* target : {&native::arm64(native::Target::System::Linux),
                                       &native::x64(native::Target::System::Linux)}) {
    native::MFunction f = selected("fn f(n: int) -> string { let t = \"\"; for i in 0..n {"
                                   " t += \"a\"; } return t; } print(f(3)); print(f(4));",
                                   *target);
    native::allocateRegisters(f, *target);
    size_t inLoop = 0;
    for (const auto& block : f.blocks) {
      if (block.loopDepth == 0) continue;
      ++inLoop;
      for (const native::MInstr& instr : block.instrs) CHECK(instr.op != native::MOp::Move);
    }
    CHECK(inLoop > 0u);
  }
}

// Somebody could see that the bytes change, or a string is needed in every round anyway.
TEST(strings_that_are_made_every_time) {
  CHECK(makesStrings("fn f(n: int) -> string { let t = \"\"; let u = t; for i in 0..n { u = t;"
                     " t = t + \"a\"; } return t + u; }"));
  CHECK(makesStrings("fn f(n: int) { let t = \"\"; for i in 0..n { t += \"a\"; print(t); } }"));
  CHECK(makesStrings("fn f(n: int) -> string { let t = \"\"; for i in 0..n { t = \"a\" + t; }"
                     " return t; }"));
}

// `find` tells by its result which way it took, and the caller asks for it again.
TEST(threading_result_of_an_inlined_function) {
  std::string dump = dumpOf(
      "fn find(n: int) -> Option<int> { if n > 9 { return Some(n * 3); } return None; }"
      "fn f(n: int) -> int { return match find(n) { Some(x) => x, None => -n }; }",
      "f");
  CHECK_EQ(count(dump, "branch "), 1u);
  CHECK_EQ(count(dump, "new."), 0u);
}

TEST(threading_flag) {
  std::string dump = dumpOf(
      "fn f(n: int) -> int { let found = false; if n % 7 == 3 { found = true; print(n); }"
      " if found { return 1; } return 2; }",
      "f");
  CHECK_EQ(count(dump, "branch "), 1u);
}

// The outcome is known on the first round only, and a way around the test would enter the
// loop in its middle.
TEST(threading_leaves_loops_alone) {
  std::string dump = dumpOf(
      "fn f(n: int) -> int { let first = true; let sum = 0; for i in 0..n {"
      " if first { first = false; print(n); } else { sum += i; } } return sum; }",
      "f");
  CHECK(count(dump, "branch ") >= 3u);
}

namespace {
// How many blocks jump back to the start of a loop, and how many calls there are, in the first
// version of the function after the pass.
std::pair<size_t, size_t> loopsAndCalls(const std::string& text) {
  Session session({}, std::cout);
  std::pair<size_t, size_t> out;
  native::BuildOptions options;
  options.passes.disabled = {"inline"};
  options.passes.observer = [&](std::string_view pass, const ir::Module& module) {
    if (pass != "loop-recursion") return;
    const ir::Function& f = *module.functions[0];
    ir::Dominators dominators(f);
    out.first = ir::Loops(f, dominators).all().size();
    for (const auto& block : f.blocks) {
      out.second += std::ranges::count_if(
          block->instrs, [](const ir::Instr* instr) { return instr->op == ir::Op::Call; });
    }
  };
  native::compileToIr(session, session.add("test", text + " print(f(1));"), options);
  return out;
}
using LoopsAndCalls = std::pair<size_t, size_t>;
}  // namespace

TEST(recursion_at_the_end_becomes_a_loop) {
  // One call is left, for every hundredth round.
  CHECK(loopsAndCalls("fn f(n: int) -> int { if n == 0 { return 7; } return f(n - 1); }") ==
        LoopsAndCalls(1, 1));
  CHECK(loopsAndCalls("fn f(n: int) -> int { return f(n + 1) + 1; }") == LoopsAndCalls(1, 1));
  // Without a sum it is worth it even if another call stays.
  CHECK(loopsAndCalls("fn f(n: int) -> int { if n < 2 { return n; } return f(f(n - 1)); }") ==
        LoopsAndCalls(1, 2));
}

TEST(recursion_that_has_to_stay) {
  // Half of the calls would stay, and the sum costs more than the other half.
  CHECK(loopsAndCalls("fn f(n: int) -> int { if n < 2 { return n; } return f(n - 1) + f(n - 2); }")
        == LoopsAndCalls(0, 2));
  // A division by zero would show it in the stack trace.
  CHECK(loopsAndCalls("fn f(n: int) -> int { if n > 9 { return 1; } return f(9 / n); }") ==
        LoopsAndCalls(0, 1));
  // The order makes a difference for these.
  CHECK(loopsAndCalls("fn f(n: int) -> int { if n < 1 { return 1; } return f(n - 1) - n; }") ==
        LoopsAndCalls(0, 1));
  CHECK(loopsAndCalls("fn g(x: float) -> float { if x < 1.0 { return x; } return x + g(x - 1.0); }"
                      " fn f(n: int) -> float { return g(1.5); }") == LoopsAndCalls(0, 1));
}

// Each level of copies adds a multiplication for every call that was left.
TEST(recursion_is_copied_into_small_functions) {
  auto inlined = [](const std::string& text) {
    std::string dump = dumpAfter({"mem2reg", "simplify-cfg", "inline"}, text + " print(f(1));");
    return std::pair(count(dump, "= mul "), count(dump, "= call "));
  };
  using MulsAndCalls = std::pair<size_t, size_t>;
  CHECK(inlined("fn f(n: int) -> int { if n < 2 { return n; } return f(n - 1) * f(n - 2); }") ==
        MulsAndCalls(15, 16));
}

// With a loop in every copy, there would soon be more values than registers.
TEST(recursion_with_a_loop_is_copied_less) {
  auto calls = [](const std::string& start) {
    std::string dump = dumpAfter({"mem2reg", "simplify-cfg", "inline"},
                                 "fn f(n: int) -> int { " + start + " if n < 2 { return n; }"
                                 " return f(n - 1) * f(n - 2); } print(f(1));");
    return count(dump, "= call ");
  };
  CHECK_EQ(calls("while n > 90 { n = n >> 1; }"), 8u);
  CHECK_EQ(calls("if n > 90 { n = n >> 1; }"), 16u);
}

// One test in front of the loop and one at its end.
TEST(rotation_moves_the_test_to_the_end) {
  std::string dump = dumpOf("fn f(n: int) -> int { let i = n; while true { if i < 9 { break; }"
                            " i = i ^ i >> 3; } return i; }", "f");
  CHECK_EQ(count(dump, "branch "), 2u);
}

// Two ways lead back to the test at the top. They meet at the copy of it at the end, and the
// first one is in front of the loop.
TEST(rotation_joins_the_ways_back) {
  std::string text = "fn f(n: int) -> int { while true { if n < 2 { return n; }"
                     " if n & 1 == 0 { print(n); n = n >> 1; continue; } n = n - 3; } }";
  auto branches = [&](std::set<std::string> passes) {
    return count(dumpAfter(std::move(passes), text), "branch ");
  };
  CHECK_EQ(branches({"simplify-cfg"}), 2u);
  CHECK_EQ(branches({"simplify-cfg", "loop-rotation"}), 3u);
}

// Otherwise a change in one function would move all those behind it.
TEST(emit_aligns_functions) {
  std::string text = "fn f(n: int) -> int { if n < 2 { return n; } return f(n - 1) + f(n - 2); }"
                     " print(f(9));";
  for (const native::Target* target : {&native::arm64(native::Target::System::MacOS),
                                       &native::x64(native::Target::System::Linux)}) {
    for (bool debugInfo : {false, true}) {
      Session session({}, std::cout);
      native::Listing listing = native::compileToAssembly(
          session, session.add("test", text), {.debugInfo = debugInfo}, *target);
      CHECK_EQ(listing.functions.size(), 2u);
      for (const auto& part : listing.functions) {
        size_t aligned = 0;
        for (const ir::Line& line : part.lines) {
          if (line.text == "  .p2align 6") ++aligned;
          if (line.text.ends_with(":") && line.text.find("loonie_fn_") != std::string::npos) break;
        }
        CHECK(aligned > 0);
      }
    }
  }
}

// Besides the lines that only describe it, the program is the same.
TEST(debug_information_changes_no_code) {
  std::string text = "fn half(x: int) -> int { return x / 2; } fn sum(xs: [int]) -> int {"
                     " let s = 0; for x in xs { s += half(x); } return s; } print(sum([1, 2, 3]));";
  for (native::Target::System system :
       {native::Target::System::MacOS, native::Target::System::Linux}) {
    for (const native::Target* target : {&native::arm64(system), &native::x64(system)}) {
      std::string code[2];
      for (bool debugInfo : {false, true}) {
        Session session({}, std::cout);
        native::Listing listing = native::compileToAssembly(
            session, session.add("test", text), {.debugInfo = debugInfo}, *target);
        int described = 0;
        for (const auto& part : listing.functions) {
          for (const ir::Line& line : part.lines) {
            bool isExtra = line.text.starts_with("  .loc ") || line.text.starts_with("  .file ") ||
                           line.text.starts_with("  .cfi_") ||
                           line.text.find("debug_range") != std::string::npos;
            described += isExtra;
            if (!isExtra) code[debugInfo] += line.text + "\n";
          }
        }
        CHECK_EQ(described > 0, debugInfo);
      }
      CHECK(code[0] == code[1]);
    }
  }
}

// Growing the array, and the error, are not in the way of the loop.
TEST(layout_rare_code_comes_last) {
  native::MFunction f = selected(
      "fn f(xs: [int], n: int) { for i in 0..n { if i == 7 { panic(\"seven\"); } push(xs, i); } }"
      " f([], 9); f([], 8);",
      native::arm64(native::Target::System::Linux));
  size_t end = 0;
  std::vector<size_t> calls;
  for (size_t b = 0; b < f.blocks.size(); ++b) {
    for (const native::MInstr& instr : f.blocks[b].instrs) {
      if (instr.op == native::MOp::Return) end = b;
      if (instr.op == native::MOp::Call) calls.push_back(b);
    }
  }
  CHECK_EQ(calls.size(), 2u);
  for (size_t call : calls) CHECK(call > end);
}

namespace {
size_t countOf(const native::MBlock& block, native::MOp op) {
  return std::ranges::count_if(block.instrs,
                               [&](const native::MInstr& instr) { return instr.op == op; });
}
}  // namespace

// Twelve numbers live on when the array grows, more than there are registers that a call keeps.
// They go to the stack there and not in every round.
TEST(layout_loop_stores_nothing) {
  std::string start, step, end;
  for (int i = 0; i < 12; ++i) {
    std::string name = "v" + std::to_string(i);
    start += "let " + name + " = n + " + std::to_string(i) + "; ";
    step += name + " = " + name + " * 3 ^ i; ";
    end += " + " + name;
  }
  std::string text = "fn f(xs: [int], n: int) -> int { " + start + "for i in 0..n { push(xs, i); " +
                     step + "} return 0" + end + "; } print(f([], 9)); print(f([], 8));";
  for (const native::Target* target : {&native::arm64(native::Target::System::Linux),
                                       &native::arm64(native::Target::System::MacOS)}) {
    native::MFunction f = selected(text, *target);
    native::allocateRegisters(f, *target);
    size_t inLoop = 0, elsewhere = 0;
    for (const auto& block : f.blocks) {
      (block.loopDepth > 0 ? inLoop : elsewhere) += countOf(block, native::MOp::StoreSlot);
    }
    CHECK_EQ(inLoop, 0u);
    CHECK(elsewhere > 0u);
  }
}

// Computing the address of a text again costs no more than loading it from the stack. So a
// function that compares with 40 texts needs no more stack than one with 20.
TEST(constants_need_no_stack) {
  auto stackOf = [](int count, const native::Target& target) {
    std::string tests;
    for (int i = 0; i < count; ++i) {
      std::string number = std::to_string(i);
      tests += "if w == \"text " + number + "\" { n += " + number + "; }\n";
    }
    std::string start = "fn f(words: [string]) -> int { let n = 0; for w in words {\n";
    std::string end = "} return n; } print(f([])); print(f([\"a\"]));";
    native::MFunction f = selected(start + tests + end, target);
    native::allocateRegisters(f, target);
    size_t loads = 0, stores = 0;
    for (const auto& block : f.blocks) {
      loads += countOf(block, native::MOp::LoadSlot);
      stores += countOf(block, native::MOp::StoreSlot);
    }
    return std::format("{} slots, {} loads, {} stores", f.slotCount, loads, stores);
  };
  for (const native::Target* target : {&native::arm64(native::Target::System::Linux),
                                       &native::x64(native::Target::System::Linux)}) {
    CHECK_EQ(stackOf(40, *target), stackOf(20, *target));
  }
}

// In the machine code, the return is in the middle of the loop. What comes behind it is still
// in the loop, and no place for something that is needed in every round.
TEST(constants_stay_in_front_of_a_loop) {
  const native::Target& target = native::arm64(native::Target::System::Linux);
  native::MFunction f = selected(
      "fn f(words: [string], n: int) -> int { for i, w in words {\n"
      "if len(w) == n { return i; } if w == \"longer text\" { n -= 1; } } return n; }"
      " print(f([], 1)); print(f([\"a\"], 2));", target);
  native::allocateRegisters(f, target);
  size_t inLoop = 0, elsewhere = 0;
  for (const auto& block : f.blocks) {
    (block.loopDepth > 0 ? inLoop : elsewhere) += countOf(block, native::MOp::Address);
  }
  CHECK_EQ(inLoop, 0u);
  CHECK(elsewhere > 0u);
}

// A product on arm64 takes one float for both of its halves. If a sum needs the same number twice in
// a register, the product must not rely on the register that only the sum has.
TEST(constants_of_pairs_and_products) {
  const std::string bodies[] = {
      "a.x = (a.x + 3.0) * 3.0; a.y = (a.y + 3.0) * 3.0;",
      "a.x = 3.0 / a.x - a.x * 3.0; a.y = 3.0 / a.y - a.y * 3.0;",
      "a.x = a.x * 3.0; a.y = a.y * 3.0;",
      "a.x = a.x - 3.0; a.y = a.y - 3.0;",
  };
  for (const native::Target* target : {&native::arm64(native::Target::System::Linux),
                                       &native::x64(native::Target::System::Linux)}) {
    for (const std::string& body : bodies) {
      native::MFunction f = selected("struct P { x: float, y: float } fn f(a: P, n: int) {"
                                     " for i in 0..n { " + body + " } }"
                                     " let p = P(1.0, 2.0); f(p, 1); f(p, 2); print(p.x);", *target);
      native::allocateRegisters(f, *target);  // finds a register that nothing has written
      for (const auto& block : f.blocks) {
        if (block.loopDepth > 0) CHECK_EQ(countOf(block, native::MOp::MoveImm), 0u);
      }
    }
  }
}

// If both come from the stack, the second one is in the register that the comparison works in. The
// smaller one of a value and itself says nothing about the other.
TEST(x64_compares_bytes_from_two_slots) {
  using native::MOp;
  native::Target target = native::x64(native::Target::System::Linux);
  native::Reg result = native::kFirstFloat, a = target.floatScratch[0], b = target.floatScratch[1];
  ir::Function source;
  native::MFunction f;
  f.source = &source;
  f.symbol = "f";
  f.blocks.resize(1);
  f.blocks[0].instrs = {{.op = MOp::LoadSlot, .def = a, .imm = 0, .isPair = true},
                        {.op = MOp::LoadSlot, .def = b, .imm = 2, .isPair = true},
                        {.op = MOp::BytesLe, .def = result, .a = a, .b = b, .isPair = true},
                        {.op = MOp::Return}};
  std::string text;
  for (const ir::Line& line : native::emitX64(f, target)) text += line.text + "\n";
  CHECK(text.find("pminub xmm15, xmm14\n") != std::string::npos);
  CHECK(text.find("pcmpeqb xmm15, xmm14\n") != std::string::npos);
  CHECK(text.find("xmm15, xmm15") == std::string::npos);
}

// It writes only half of its register and would wait for the old value of the rest.
TEST(x64_roots_forget_the_old_value) {
  using native::MOp;
  native::Target target = native::x64(native::Target::System::Linux);
  native::Reg a = native::kFirstFloat, b = native::kFirstFloat + 1;
  ir::Function source;
  native::MFunction f;
  f.source = &source;
  f.symbol = "f";
  f.blocks.resize(1);
  f.blocks[0].instrs = {{.op = MOp::FSqrt, .def = b, .a = a},
                        {.op = MOp::FSqrt, .def = b, .a = b},
                        {.op = MOp::FSqrt, .def = a, .a = b, .isPair = true},
                        {.op = MOp::Return}};
  std::string text;
  for (const ir::Line& line : native::emitX64(f, target)) text += line.text + "\n";
  CHECK(text.find("  xorpd xmm1, xmm1\n  sqrtsd xmm1, xmm0\n  sqrtsd xmm1, xmm1\n"
                  "  sqrtpd xmm0, xmm1\n") != std::string::npos);
}

// Loads stay as they are, see emitJoined().
TEST(arm64_joins_neighbouring_stores) {
  using native::MOp;
  native::Target target = native::arm64(native::Target::System::Linux);
  const native::Reg v0 = native::kFirstFloat;
  auto assembly = [&](int64_t first, int64_t second, native::Reg base) {
    ir::Function source;
    native::MFunction f;
    f.source = &source;
    f.symbol = "f";
    f.blocks.resize(1);
    f.blocks[0].instrs = {{.op = MOp::Load, .def = v0, .a = 1, .imm = 0, .isPair = true},
                          {.op = MOp::Load, .def = v0 + 1, .a = 1, .imm = 16, .isPair = true},
                          {.op = MOp::Store, .a = 0, .c = v0, .imm = first, .isPair = true},
                          {.op = MOp::Store, .a = base, .c = v0 + 1, .imm = second, .isPair = true},
                          {.op = MOp::Return}};
    std::string text;
    for (const ir::Line& line : native::emitArm64(f, target)) text += line.text + "\n";
    CHECK_EQ(count(text, "ldr q"), 2u);
    return text;
  };
  CHECK(assembly(32, 48, 0).find("stp q0, q1, [x0, #32]\n") != std::string::npos);
  CHECK(assembly(1008, 1024, 0).find("stp q0, q1, [x0, #1008]\n") != std::string::npos);
  CHECK_EQ(count(assembly(1024, 1040, 0), "str q"), 2u);  // too far for one instruction
  CHECK_EQ(count(assembly(32, 64, 0), "str q"), 2u);
  CHECK_EQ(count(assembly(48, 32, 0), "str q"), 2u);
  CHECK_EQ(count(assembly(32, 48, 1), "str q"), 2u);
}

TEST(dead_moves_are_removed) {
  using native::MOp;
  native::MFunction f;
  f.blocks.resize(3);
  f.blocks[0] = {.instrs = {{.op = MOp::MoveImm, .def = 1, .imm = 5},  // only for register 3
                            {.op = MOp::MoveImm, .def = 2, .imm = 7},
                            {.op = MOp::Move, .def = 3, .a = 1},       // overwritten in the loop
                            {.op = MOp::LoadSlot, .def = 4},           // read behind the loop
                            {.op = MOp::Jump, .target = 1}},
                 .succs = {1}};
  f.blocks[1] = {.instrs = {{.op = MOp::Add, .def = 3, .a = 2, .imm = 1},
                            {.op = MOp::Move, .def = 2, .a = 3},       // read in the next round
                            {.op = MOp::Branch, .a = 3, .imm = 9, .target = 1, .otherwise = 2}},
                 .preds = {0, 1},
                 .succs = {1, 2}};
  f.blocks[2] = {.instrs = {{.op = MOp::Move, .def = 0, .a = 4},
                            {.op = MOp::Return, .uses = native::maskOf(0)}},
                 .preds = {1}};
  native::removeDeadMoves(f);
  std::string left;
  for (const native::MInstr& instr : f.blocks[0].instrs) left += std::format("{} ", instr.def);
  CHECK_EQ(left, "2 4 -1 ");
  CHECK_EQ(f.blocks[1].instrs.size(), 3u);
  CHECK_EQ(f.blocks[2].instrs.size(), 2u);
}

// arm64 has one instruction for `r + 1 if a < b, else r`.
TEST(layout_counting_takes_one_instruction) {
  using native::MOp;
  auto count = [](const std::string& body, const native::Target& target, MOp op) {
    native::MFunction f = selected("fn f(xs: [int], x: int) -> int { let r = 0;"
                                   " for v in xs { " + body + " } return r; }"
                                   " print(f([1], 2)); print(f([2], 1));", target, kNoVectors);
    size_t out = 0;
    for (const auto& block : f.blocks) out += countOf(block, op);
    return out;
  };
  const native::Target& arm64 = native::arm64(native::Target::System::Linux);
  const native::Target& x64 = native::x64(native::Target::System::Linux);
  for (std::string body : {"if v > x { r += 1; }", "if v > x { r += 0; } else { r += 1; }"}) {
    CHECK_EQ(count(body, arm64, MOp::Select), 1u);
    CHECK_EQ(count(body, arm64, MOp::Add), 1u);  // for the next item
    CHECK_EQ(count(body, x64, MOp::Add), 2u);
  }
  // Nothing to save if the sum is needed anyway.
  CHECK_EQ(count("let s = r + 1; if v > x { r = s; } r = r ^ s;", arm64, MOp::Add), 2u);
}

// A call that only returns does not make a stack frame, one that needs it does it once.
TEST(early_exit_makes_no_frame) {
  auto emitted = [](const std::string& text, const native::Target& target) {
    Session session({}, std::cout);
    native::Listing listing =
        native::compileToAssembly(session, session.add("test", text), {}, target);
    for (const auto& part : listing.functions) {
      if (part.name == "f") return part.lines;
    }
    throw std::runtime_error("there is no function f");
  };
  // Has the frame been made in front of the first return?
  auto check = [&](const std::string& text, const native::Target& target, bool isEarly) {
    std::vector<ir::Line> lines = emitted(text, target);
    size_t made = 0;
    std::vector<size_t> madeBefore;  // each return
    for (const ir::Line& line : lines) {
      made += line.text.starts_with("  push rbp") || line.text.starts_with("  stp x29, x30");
      if (line.text == "  ret") madeBefore.push_back(made);
    }
    CHECK_EQ(made, 1u);
    CHECK(madeBefore.size() > 0u);
    CHECK_EQ(madeBefore.front(), isEarly ? 0u : 1u);
  };
  for (native::Target::System system :
       {native::Target::System::MacOS, native::Target::System::Linux}) {
    for (const native::Target* target : {&native::arm64(system), &native::x64(system)}) {
      check("fn f(n: int) -> int { if n < 2 { return n; } return f(n - 1) + f(n - 2); }"
            " print(f(9));", *target, true);
      // Both ways end in the same return.
      check("fn f(n: int) -> int { let r = n; if n > 1 { r = f(n - 1) + f(n - 2); } return r; }"
            " print(f(9));", *target, true);
      // The test itself needs a call.
      check("fn g(n: int) -> int { return if n < 2 { n } else { g(n - 1) + g(n - 2) }; }"
            " fn f(n: int) -> int { if g(n) < 2 { return n; } return f(n - 1) + f(n - 2); }"
            " print(f(9));", *target, false);
    }
  }
}

// The machine code of the function `f`, without labels and directives.
std::vector<std::string> instructionsOf(const std::string& text, const native::Target& target) {
  Session session({}, std::cout);
  native::BuildOptions options;
  options.passes.disabled = {"inline"};
  native::Listing listing =
      native::compileToAssembly(session, session.add("test", text), options, target);
  std::vector<std::string> instructions;
  for (const auto& part : listing.functions) {
    if (part.name != "f") continue;
    for (const ir::Line& line : part.lines) {
      bool isInstruction = line.text.starts_with("  ") && !line.text.starts_with("  .");
      if (isInstruction) instructions.push_back(line.text.substr(2));
    }
  }
  return instructions;
}

// x86-64 has 16 registers for floats and pairs. This loop needs a limit, eight totals, and what one
// group of rounds works with. So the groups have to follow each other.
TEST(vector_loops_keep_everything_in_registers) {
  std::string text = "fn f(x: [float], sizes: [int], limit: float) -> int {"
                     " let n = 0; let total = 0;"
                     " for i in 0..len(x) { if x[i] > limit { n += 1; total += sizes[i]; } }"
                     " return total - n; } print(f([1.0], [2], 0.5));";
  int comparisons = 0, slots = 0;
  for (const auto& instr : instructionsOf(text, native::x64(native::Target::System::Linux))) {
    comparisons += instr.starts_with("cmpltpd");
    slots += instr.find("xmmword ptr [rsp") != std::string::npos;
  }
  CHECK_EQ(comparisons, 4);
  CHECK_EQ(slots, 0);
}

// This one has room for the values of all groups.
TEST(vector_loops_load_all_groups_first) {
  std::string text = "fn f(y: [float], x: [float], a: float) {"
                     " for i in 0..len(y) { y[i] = y[i] + a * x[i]; } } f([1.0], [2.0], 0.5);";
  std::string order;
  for (const auto& instr : instructionsOf(text, native::x64(native::Target::System::Linux))) {
    if (instr.starts_with("movupd xmm")) order += 'l';
    if (instr.starts_with("mulpd")) order += 'm';
    if (instr.starts_with("movupd xmmword")) order.back() = 's';
  }
  CHECK_EQ(order, "llllmmss");
}

TEST(select_multiplies_with_an_addition) {
  auto instructions = [](const std::string& result, const native::Target& target) {
    std::string out;
    std::string text = "fn f(x: int, y: int) -> int { return " + result + "; } print(f(1, 2));";
    for (const std::string& instr : instructionsOf(text, target)) out += instr + "\n";
    return out;
  };
  const native::Target& arm = native::arm64(native::Target::System::Linux);
  CHECK_EQ(instructions("x * 17", arm), "add x0, x0, x0, lsl #4\nret\n");
  CHECK_EQ(instructions("y - x * 3", arm), "add x0, x0, x0, lsl #1\nsub x0, x1, x0\nret\n");
  const native::Target& intel = native::x64(native::Target::System::Linux);
  CHECK_EQ(instructions("x * 9", intel), "lea rax, [rdi + rdi*8]\nret\n");
  CHECK_EQ(instructions("x + y * 4", intel), "lea rax, [rdi + rsi*4]\nret\n");
}

TEST(coalesce_loop_variable) {
  using native::MOp;
  native::MFunction f;
  native::Reg zero = f.newRegister(false), i = f.newRegister(false), next = f.newRegister(false);
  const native::Target& target = native::hostTarget();
  f.blocks.resize(3);
  f.blocks[0] = {.instrs = {{.op = MOp::MoveImm, .def = zero}, {.op = MOp::Jump, .target = 1}},
                 .succs = {1}};
  f.blocks[1] = {.phis = {{i, {zero, next}}},
                 .instrs = {{.op = MOp::Call, .clobbers = target.callerSaved},
                            {.op = MOp::Add, .def = next, .a = i, .imm = 1},
                            {.op = MOp::Branch, .a = next, .imm = 9, .target = 1, .otherwise = 2}},
                 .preds = {0, 1},
                 .succs = {1, 2},
                 .loopDepth = 1};
  f.blocks[2] = {.instrs = {{.op = MOp::Return}}, .preds = {1}};
  native::coalescePhis(f, target);
  CHECK(f.blocks[1].phis.empty());
  CHECK_EQ(f.blocks[1].instrs[1].def, f.blocks[1].instrs[1].a);
  CHECK_EQ(f.blocks[0].instrs[0].def, f.blocks[1].instrs[1].def);
}

// How many loads and stores of two floats the function has, and how many tests of whether two
// arrays are the same one.
std::string vectorWork(const std::string& loop) {
  std::string dump = dumpOf("fn f(x: [float], y: [float], a: float, n: int) { " + loop + " }", "f");
  int loads = 0, stores = 0, tests = 0;
  std::set<std::string> pairs;
  std::istringstream lines(dump);
  for (std::string line; std::getline(lines, line);) {
    if (line.find(": f64x2 = ") != std::string::npos) pairs.insert(line.substr(2, line.find(':') - 2));
    loads += line.find(": f64x2 = item.get") != std::string::npos;
    stores += line.find("item.set") != std::string::npos && pairs.contains(line.substr(line.rfind('%')));
    tests += line.find(" = not %") != std::string::npos;
  }
  return std::format("{} loads, {} stores, {} tests", loads, stores, tests);
}

TEST(vectors_do_four_rounds_at_once) {
  CHECK_EQ(vectorWork("for i in 0..n { y[i] = y[i] + a * x[i]; }"), "4 loads, 2 stores, 0 tests");
  CHECK_EQ(vectorWork("for i in 0..n { y[i] = a; }"), "0 loads, 2 stores, 0 tests");
  CHECK_EQ(vectorWork("for i in 0..n { y[i] = sqrt(float(i)); }"), "0 loads, 2 stores, 0 tests");
  // Only right if x and y are different arrays.
  CHECK_EQ(vectorWork("for i in 1..n { y[i] = x[i - 1] - x[i]; }"), "4 loads, 2 stores, 1 tests");
  CHECK_EQ(vectorWork("for i in 0..n { y[i] *= x[0]; }"), "2 loads, 2 stores, 1 tests");
}

// If the fast loop has every value that is needed behind the loop, it can go there itself.
TEST(vectors_leave_a_round_only_if_they_have_to) {
  auto finishes = [](const std::string& loop) {
    std::string dump = dumpOf("fn f(x: [int], y: [int], n: int) -> int { let a = 0; let b = 0; " +
                              loop + " return a + b; }", "f");
    CHECK(dump.find(": i64x2 = item.get") != std::string::npos);
    return dump.find(" = eq %") != std::string::npos;
  };
  CHECK(finishes("for i in 0..n { y[i] = x[i] + 1; }"));
  CHECK(finishes("for v in x { a += v; b -= v; }"));
  CHECK(finishes("let i = 0; while i < n { a += x[i]; i += 1; } b = i;"));
  CHECK(!finishes("for i in 0..n { y[i] = x[i] + 1; b = y[i]; }"));  // b is of the last round
}

TEST(vectors_need_rounds_that_do_not_depend_on_each_other) {
  for (const char* loop : {
           "for i in 1..n { x[i] = x[i - 1] * a; }",            // each needs the one before
           "let s = 0.0; for v in x { s += v; } y[0] = s;",      // the order of a sum matters
           "for i in 0..n { x[i] = a; if x[i] > y[i] { break; } }",
           "for i in 0..n { x[i] = y[i * 2]; }",
           "for i in 0..n { x[i] = a; push(y, a); }",
           "for i in 0..n { x[i] = a; print(i); }"}) {
    CHECK(vectorWork(loop).starts_with("0 loads, 0 stores"));
  }
}

// How often the function loads sixteen bytes, and how often it counts some of them.
std::string byteWork(const std::string& loop) {
  std::string dump = dumpOf("fn f(s: string, t: string, flags: [bool], n: int) -> int { let a = 0; "
                            "let b = 0; " + loop + " return a + 10 * b; }", "f");
  auto count = [&](const std::string& what) {
    int n = 0;
    for (size_t at = 0; (at = dump.find(what, at)) != std::string::npos; ++at) ++n;
    return n;
  };
  return std::format("{} loads, {} counts", count("= bytes.get"), count("= bytes.count"));
}

TEST(bytes_are_counted_sixteen_at_a_time) {
  CHECK_EQ(byteWork("for c in s { if c == 'x' { a += 1; } }"), "1 loads, 1 counts");
  CHECK_EQ(byteWork("for c in s { if c >= 'a' && c <= 'z' || c == '_' { a += 1; } else { b += 1; } }"),
           "1 loads, 2 counts");
  CHECK_EQ(byteWork("for i in 0..n { if s[i] == t[i] { a += 1; } }"), "2 loads, 1 counts");
  CHECK_EQ(byteWork("for i in 1..n { if s[i] != s[i - 1] { a += 1; } }"), "2 loads, 1 counts");
  CHECK_EQ(byteWork("for flag in flags { if !flag { a += 1; } }"), "1 loads, 1 counts");
  CHECK_EQ(byteWork("for c in s { if int(c) == n { a += 1; } }"), "1 loads, 1 counts");
  CHECK_EQ(byteWork("let x = s[0]; for c in s { if c == x { a += 1; } }"), "1 loads, 1 counts");
}

TEST(bytes_need_a_loop_that_only_counts) {
  for (const char* loop : {
           "for c in s { if c == 'x' { a += 2; } }",
           "for c in s { if c == 'x' { a = a * 2 + 1; } }",
           "for c in s { if c == 'x' { a += 1; b += a; } }",
           "for c in s { if c == 'x' { a += 1; } if c < 'y' { a += 1; } }",  // up to 2 in a round
           "for c in s { if c == 'x' { break; } a += 1; }",
           "for c in s { if c == 'x' { a += 1; print(a); } }",
           "for i in 0..n { if s[i * 2] == 'x' { a += 1; } }",
           "for i in 0..n { if i == 7 { a += 1; } }"}) {
    CHECK_EQ(byteWork(loop), "0 loads, 0 counts");
  }
}

TEST(vectors_work_on_ints_and_add_them_up) {
  auto work = [](const std::string& loop) {
    std::string dump = dumpOf("fn f(x: [int], y: [int], n: int, k: int) -> int { let a = 0; "
                              "let b = 0; " + loop + " return a ^ b; }", "f");
    auto count = [&](const std::string& what) {
      int n = 0;
      for (size_t at = 0; (at = dump.find(what, at)) != std::string::npos; ++at) ++n;
      return n;
    };
    return std::format("{} loads, {} sums", count(": i64x2 = item.get"), count("= add_halves"));
  };
  CHECK_EQ(work("for v in x { a += v; }"), "4 loads, 1 sums");
  CHECK_EQ(work("for v in x { a = a - v; b = v + b; }"), "4 loads, 2 sums");
  CHECK_EQ(work("for i in 0..n { a += (x[i] ^ k) - y[i]; }"), "8 loads, 1 sums");
  CHECK_EQ(work("for i in 0..n { y[i] = x[i] + k; }"), "2 loads, 0 sums");
  CHECK_EQ(work("for i in 1..n { y[i] = x[i] - x[i - 1]; }"), "4 loads, 0 sums");
  for (const char* loop : {
           "for v in x { a += v; print(a); }",           // somebody looks at the sum
           "for v in x { a = v - a; }",                   // the order matters
           "for v in x { a += v; a = a ^ k; }",
           "for v in x { a += v * k; }",                  // see the next test
           "for i in 1..n { x[i] = x[i - 1] + k; }",
           "for i in 0..n { a += i; }"}) {
    CHECK_EQ(work(loop), "0 loads, 0 sums");
  }
}

TEST(sums_of_products_have_four_totals) {
  auto products = [](const std::string& loop) {
    std::string dump = dumpOf("fn f(x: [int], y: [int], n: int, k: int) -> int { let a = 0; " +
                              loop + " return a; }", "f");
    int n = 0;
    for (size_t at = 0; (at = dump.find("= mul ", at)) != std::string::npos; ++at) ++n;
    return n;
  };
  // Four, and one in the old loop.
  CHECK_EQ(products("for v in x { a += v * k; }"), 5);
  CHECK_EQ(products("for i in 0..n { a -= x[i] * y[i] + k; }"), 5);
  CHECK_EQ(products("for v in x { if v > k { a += v * v; } }"), 5);
  CHECK_EQ(products("for i in 0..n { a = max(a, x[i] * y[i]); }"), 5);
  CHECK_EQ(products("for i in 0..n { y[i] = x[i] * k; }"), 1);  // waits for nothing
  CHECK_EQ(products("for v in x { a = a * k + v; }"), 1);
}

TEST(vectors_find_the_best_and_choose) {
  auto work = [](const std::string& loop, bool comparesInts = true) {
    native::BuildOptions options;
    options.passes.comparesPairsOfInts = comparesInts;
    std::string dump = dumpOf(
        "fn f(x: [int], y: [float], n: int, k: int, z: float) -> string { let a = 0; let b = 0; "
        "let u = z; let v = z; " + loop + " return f\"{a} {b} {u} {v}\"; }", "f", options);
    std::string found;
    for (const char* op : {"max", "min", "select", "lt", "le", "eq"}) {
      int n = 0;
      std::string text = std::format("= pair.{} ", op);
      for (size_t at = 0; (at = dump.find(text, at)) != std::string::npos; ++at) ++n;
      if (n > 0) found += std::format("{}{} {}", found.empty() ? "" : ", ", n, op);
    }
    return found;
  };
  // Four in the loop, and three behind it.
  CHECK_EQ(work("for i in x { if i > a { a = i; } }"), "7 max");
  CHECK_EQ(work("for i in x { a = min(i, a); }"), "7 min");
  CHECK_EQ(work("for i in y { u = min(u, i); v = max(v, i); }"), "7 max, 7 min");
  CHECK_EQ(work("for i in y { if !(i <= u) { u = i; } }"), "");  // takes a NaN
  CHECK_EQ(work("for i in x { if i > a { a = i; b += 1; } }"), "");
  CHECK_EQ(work("for i in x { if i > a { a = i; } if i < a { a = i; } }"), "");
  CHECK_EQ(work("for i in 0..len(y) { if y[i] > u { u = y[i]; } y[i] = 0.0; }"), "");

  CHECK_EQ(work("for i in x { if i > k { a += 1; } }"), "4 lt");
  CHECK_EQ(work("for i in x { if i >= k { a += i; } else { b += 1; } }"), "4 le");
  CHECK_EQ(work("for i in x { if i >= k && i < n { a += i; } }"), "4 lt, 4 le");
  CHECK_EQ(work("for i in x { if i >= k && i < n { a += i; } else { b += 1; } }"), "");  // jumps
  CHECK_EQ(work("for i in y { if i == z { a += 1; } }"), "4 eq");
  CHECK_EQ(work("for i in 0..len(y) { y[i] = max(y[i], z); }"), "2 select, 2 lt");
  // The rounds that do not store write the old item. But that is only known if they have read it,
  // and if nobody else has written to it.
  CHECK_EQ(work("for i in 0..len(y) { if y[i] < z { y[i] = z; } }"), "2 select, 2 lt");
  CHECK_EQ(work("for i in 0..len(x) { if x[i] < k { } else { x[i] = a; } }"), "2 select, 2 lt");
  CHECK_EQ(work("for i in x { if i > k { x[0] = i; } }"), "");
  CHECK_EQ(work("for i in 0..n { if x[i] > k { y[i] = z; } }"), "");
  CHECK_EQ(work("for i in 0..n { let old = x[i]; x[i] = k; if old > k { x[i] = old; } }"), "");
  CHECK_EQ(work("for i in 0..n { a += x[i]; if k > 3 { x[i] = 0; } }"), "");  // easy to guess
  // Without such an instruction for ints, pairs only for floats. See the next test.
  CHECK_EQ(work("for i in x { if i > a { a = i; } }", false), "");
  CHECK_EQ(work("for i in x { if i > k { a += 1; } }", false), "");
  CHECK_EQ(work("for i in y { if i > z { a += 1; } }", false), "4 lt");
}

// Not two rounds in one register, but four totals that do not wait for each other.
TEST(vectors_choose_between_single_ints_without_such_pairs) {
  native::BuildOptions options;
  options.passes.comparesPairsOfInts = false;
  auto count = [&](const std::string& loop, const std::string& what) {
    std::string dump = dumpOf("fn f(x: [int], k: int) -> int { let a = 0; " + loop +
                              " return a; }", "f", options);
    int n = 0;
    for (size_t at = 0; (at = dump.find(what, at)) != std::string::npos; ++at) ++n;
    return n;
  };
  auto comparisons = [&](const std::string& loop) { return count(loop, "= lt %"); };
  // One and the two for the counter are in the old loop, and four in the fast one. Behind that,
  // the four numbers become one.
  CHECK_EQ(comparisons("for i in 0..len(x) { x[i] = max(x[i], k); }"), 3);
  CHECK_EQ(comparisons("for i in 0..len(x) { if x[i] > k { x[i] = k; } }"), 7);
  // Such a store keeps its condition. If that is easy to guess, a store in every round costs more.
  CHECK_EQ(count("for i in 0..len(x) { if x[i] > k { x[i] = k; } }", "item.set"), 5);
  CHECK_EQ(count("for i in 0..len(x) { if x[i] > k { x[i] = k; } }", "= select"), 0);
  CHECK_EQ(comparisons("for v in x { if v > k { a += 1; } }"), 7);
  CHECK_EQ(comparisons("for v in x { if v > a { a = v; } }"), 10);
}

TEST(equal_counters_become_one) {
  auto phis = [](const std::string& loop) {
    std::string dump = dumpOf("fn f(x: [int], n: int) { let j = 0; " + loop + " }", "f");
    int n = 0;
    for (size_t at = 0; (at = dump.find("= phi", at)) != std::string::npos; ++at) ++n;
    return n;
  };
  CHECK_EQ(phis("for i in 0..n { print(i, j); j += 1; }"), 1);
  CHECK_EQ(phis("for i in 0..n { print(i, j); j = 1 + j; }"), 1);
  CHECK_EQ(phis("for i in 1..n { print(i, j); j += 1; }"), 2);   // do not start alike
  CHECK_EQ(phis("for i in 0..n { print(i, j); j += 2; }"), 2);
  CHECK_EQ(phis("for i in 0..n { print(i, j); j += x[0]; }"), 2);
}

TEST(equality_with_a_literal_happens_in_place) {
  auto counts = [](const std::string& test) {
    std::string dump = dumpOf("fn f(s: string, t: string) -> bool { return " + test + "; }", "f");
    auto count = [&](const std::string& what) {
      int n = 0;
      for (size_t at = 0; (at = dump.find(what, at)) != std::string::npos; ++at) ++n;
      return n;
    };
    return std::format("{} lengths, {} bytes, {} calls", count("= string.len"),
                       count("= string.byte"), count("runtime StringEqual"));
  };
  CHECK_EQ(counts("s == \"\""), "1 lengths, 0 bytes, 0 calls");
  CHECK_EQ(counts("s == \"abcd\""), "1 lengths, 4 bytes, 0 calls");
  CHECK_EQ(counts("\"abc\" != s"), "1 lengths, 3 bytes, 0 calls");
  CHECK_EQ(counts("s == \"abcde\""), "1 lengths, 0 bytes, 1 calls");
  // The length is only read once.
  CHECK_EQ(counts("s == \"abcde\" || s == \"vwxyz!\""), "1 lengths, 0 bytes, 2 calls");
  CHECK_EQ(counts("s == t"), "0 lengths, 0 bytes, 1 calls");
  CHECK_EQ(counts("\"ab\" == \"ac\""), "0 lengths, 0 bytes, 0 calls");
}

TEST(ir_inverse_replaces_a_division) {
  // Around every place where the quotient changes and at the ends of the range.
  for (int64_t divisor : {2, 3, 5, 6, 7, 9, 10, 11, 25, 60, 100, 125, 625, 641, 1000, 10007,
                          1000000007, 6700417, 2147483647}) {
    opt::Inverse inverse = opt::inverseOf(divisor);
    for (int64_t near : {int64_t{0}, divisor, 7 * divisor, INT64_MAX / divisor * divisor,
                         INT64_MIN / divisor * divisor, INT64_MAX, INT64_MIN}) {
      for (int64_t offset = -2; offset <= 2; ++offset) {
        int64_t x;
        if (__builtin_add_overflow(near, offset, &x)) continue;
        auto high = static_cast<int64_t>(static_cast<__int128_t>(x) * inverse.multiplier >> 64);
        if (inverse.multiplier < 0) high += x;
        CHECK_EQ((high >> inverse.shift) + (x < 0 ? 1 : 0), x / divisor);
      }
    }
  }
}

TEST(ir_short_inverse_is_exact_up_to_a_limit) {
  int found = 0;
  for (int64_t divisor : {3, 5, 6, 7, 9, 10, 11, 25, 60, 100, 641, 1000, 10007, 1000000007,
                          2147483647}) {
    for (int64_t highest : {int64_t{0}, divisor - 1, divisor, int64_t{999}, int64_t{999999},
                            int64_t{INT32_MAX}}) {
      auto inverse = opt::shortInverseOf(divisor, highest);
      if (!inverse) continue;
      ++found;
      CHECK(inverse->multiplier > 0 && inverse->multiplier <= INT32_MAX);
      for (int64_t near : {int64_t{0}, divisor, highest / divisor * divisor, highest}) {
        for (int64_t x = near - 2; x <= near + 2; ++x) {
          if (x < 0 || x > highest) continue;
          CHECK_EQ(x * inverse->multiplier >> inverse->shift, x / divisor);
        }
      }
    }
  }
  CHECK_EQ(found > 70, true);
  CHECK(!opt::shortInverseOf(10, int64_t{INT32_MAX} + 1));
  CHECK(!opt::shortInverseOf(7, INT32_MAX));  // would need 32 bits
}

TEST(ir_short_inverse_needs_a_limit) {
  auto usesHighHalf = [](const std::string& loop) {
    std::string dump = dumpOf("fn f(n: int) -> int { let a = 0; " + loop + " return a; }", "f");
    CHECK(dump.find("= mul ") != std::string::npos);
    return dump.find("= mul_high") != std::string::npos;
  };
  CHECK(!usesHighHalf("for i in 0..1000000 { a = a ^ i % 10; }"));
  CHECK(!usesHighHalf("if n >= 0 && n < 60000 { a = n / 60; a = a * n; }"));
  CHECK(usesHighHalf("for i in 0..n { a = a ^ i % 10; }"));
  CHECK(usesHighHalf("if n < 60000 { a = n / 60; a = a * n; }"));
}

TEST(inline_closure_that_a_function_returns) {
  std::string script = dumpOf(
      "fn adder(step: int) -> fn(int) -> int { return fn(x: int) -> int { return x + step; }; }\n"
      "let add = adder(5);\n"
      "for i in 0..3 { print(add(i)); }",
      "script");
  CHECK(!script.empty());
  CHECK(script.find("call") == std::string::npos);
  CHECK(script.find("new.closure") == std::string::npos);
}

namespace {
// The dump of a function with this body. a and b may be the same object.
std::string withVectors(const std::string& body) {
  return dumpOf("struct V { x: float, y: float, z: float }\n"
                "fn f(a: V, b: V, m: float) -> float { " + body + " return 0.0; }", "f");
}
size_t pairsIn(const std::string& dump) {
  size_t count = 0;
  for (size_t at = 0; (at = dump.find(": f64x2 =", at)) != std::string::npos; ++at) ++count;
  return count;
}
}  // namespace

TEST(pairs_join_neighbouring_fields) {
  for (std::string body : {"a.x = a.x - b.x * m; a.y = a.y - b.y * m;",
                           "a.y = a.y - b.y * m; a.x = a.x - b.x * m;"}) {
    // Two loads, m twice, a multiplication and a subtraction.
    std::string dump = withVectors(body);
    CHECK_EQ(pairsIn(dump), 5u);
    CHECK(dump.find(": f64 = field.get") == std::string::npos);
  }
  std::string sum = withVectors("return b.x * b.x + b.y * b.y;");
  CHECK_EQ(pairsIn(sum), 2u);
  CHECK(sum.find("add_halves") != std::string::npos);
}

namespace {
// How many instructions `op` are in loops of a single block, once f has this body.
size_t inLoop(std::string_view op, const std::string& body,
              std::set<std::string> passes = {"last-round"}) {
  passes.insert({"simplify-cfg", "gvn", "loop-rotation", "licm"});
  std::string dump = dumpAfter(passes,
                               "struct C { value: int, step: int } fn g() { print(1); }"
                               "fn f(xs: [int], ys: [int], a: C, b: C, n: int, t: string) -> int {"
                               " let s = 0; " + body + " return s; }"
                               "print(f([1, 2], [3, 4], C(1, 2), C(3, 4), 2, \"ab\"));");
  std::istringstream lines(dump);
  bool isLoop = false;
  size_t found = 0;
  for (std::string line; std::getline(lines, line);) {
    if (line.starts_with("b")) {
      std::string name = line.substr(0, line.find(':'));
      isLoop = (line + " ").find(" " + name + " ") != line.npos;
    } else if (isLoop && line.find(op) != line.npos) {
      ++found;
    }
  }
  return found;
}
}  // namespace

TEST(last_round_keeps_what_was_there) {
  const std::tuple<std::string, std::string, size_t, size_t> cases[] = {
      // Written by the last round, or by the one before that.
      {"item.get", "for i in 1..len(xs) { xs[i] = xs[i] + xs[i - 1]; }", 2, 1},
      {"item.get", "for i in 2..len(xs) { xs[i] = xs[i - 1] ^ xs[i - 2]; }", 2, 0},
      {"item.get", "for i in 2..len(xs) { xs[i] = xs[i - 2] ^ xs[i - 1]; }", 2, 0},
      // Another array of the same type can be written, but not at this place.
      {"item.get", "for i in 1..n { ys[i] = xs[i - 1]; xs[i] = i; }", 1, 0},
      {"field.get", "for i in 0..n { a.value = a.value * 3 + i; }", 1, 0},
      {"mul", "let i = 0; while i * i < n { s += i * i; i += 1; }", 2, 1},
  };
  for (const auto& [op, body, before, after] : cases) {
    CHECK_EQ(inLoop(op, body, {}), before);
    CHECK_EQ(inLoop(op, body), after);
  }
}

// The test of xs[i] comes first in every round, so the read behind it cannot simply move out.
TEST(last_round_reads_the_same_character_once) {
  std::string body = "if n > 0 && n < len(t) { for i in 0..n { s += xs[i] ^ int(t[n]); } }";
  CHECK_EQ(inLoop("string.byte", body, {"check-elimination"}), 1u);
  CHECK_EQ(inLoop("string.byte", body, {"check-elimination", "last-round"}), 0u);
}

// To keep that saves a load, but costs a register and a move in every round.
TEST(last_round_reads_again_what_was_only_read) {
  const std::pair<std::string, std::string> cases[] = {
      {"item.get", "for i in 0..len(xs) - 1 { s += xs[i] * xs[i + 1]; }"},
      {"string.byte", "for i in 1..n { s += int(t[i]) ^ int(t[i - 1]); }"},
  };
  for (const auto& [op, body] : cases) CHECK_EQ(inLoop(op, body), 2u);
}

TEST(last_round_reads_again_what_may_have_changed) {
  const std::tuple<std::string, std::string, size_t> cases[] = {
      // xs and ys can be the same array.
      {"item.get", "for i in 0..n { s += xs[i]; xs[i + 1] = i; ys[i + 1] = 5; }", 1},
      {"field.get", "for i in 0..n { a.value = a.value + 1; b.value = i; }", 1},
      // Any function can change them.
      {"item.get", "for i in 1..n { xs[i] = i; g(); s += xs[i - 1]; }", 1},
      // Not known whether the last round wrote to this place.
      {"item.get", "for i in 0..n { xs[s & 7] = i; s += xs[i]; }", 1},
      // In the first round the place may not exist, and something happens before that shows.
      {"item.get", "for i in 0..n { print(i); s += xs[i - 1]; xs[i] = i; }", 1},
  };
  for (const auto& [op, body, count] : cases) CHECK_EQ(inLoop(op, body), count);
}

namespace {
// The loads (l), stores (s), products (m), divisions (d), calls (c) and checks (k) of f, in order.
std::string orderAfterEarlyWork(const std::string& body, std::set<std::string> passes = {}) {
  passes.insert("early-work");
  std::string dump = dumpAfter(passes,
                               "struct V { x: float, y: float } fn g() { print(1); }"
                               "let late = V(1.0, 2.0);"
                               "fn f(a: V, b: V, m: float) -> float { " + body + " }"
                               "print(f(V(1.0, 2.0), V(1.0, 2.0), 3.0));");
  const std::pair<std::string_view, char> letters[] = {
      {"field.get", 'l'}, {"item.get", 'l'}, {"field.set", 's'}, {"fmul", 'm'},
      {"fdiv", 'd'}, {" call ", 'c'}, {"check.", 'k'}};
  std::string order;
  std::istringstream lines(dump);
  for (std::string line; std::getline(lines, line);) {
    for (auto [op, letter] : letters) {
      if (line.find(op) != line.npos) order += letter;
    }
  }
  return order;
}
}  // namespace

TEST(early_work_moves_in_front_of_a_division) {
  CHECK_EQ(orderAfterEarlyWork("let q = m / a.x; return q + b.y * m;"), "llmd");
  // A store to another field does not matter.
  CHECK_EQ(orderAfterEarlyWork("a.x = m / a.x; return b.y * m;"), "llmds");
  // The load alone has nothing to win.
  CHECK_EQ(orderAfterEarlyWork("let q = m / a.x; return q + b.y;"), "ldl");
}

TEST(early_work_leaves_what_has_to_wait) {
  CHECK_EQ(orderAfterEarlyWork("let q = m / a.x; return q * m;"), "ldm");
  // a and b can be the same object.
  CHECK_EQ(orderAfterEarlyWork("a.y = m / a.x; return b.y * m;"), "ldslm");
  // A pair is stored that has this field as its second one, or loaded.
  CHECK_EQ(orderAfterEarlyWork("let q = m / a.x; a.x = b.x * q; a.y = b.y * q;"
                               "return q + b.y * m;", {"float-pairs"}), "ldlmslm");
  CHECK_EQ(orderAfterEarlyWork("let q = m / a.x; a.y = q; b.x = b.x * m; b.y = b.y * m;"
                               "return q;", {"float-pairs"}), "ldslms");
  // No value should have to survive a call for this.
  CHECK_EQ(orderAfterEarlyWork("let q = m / a.x; g(); return q + b.y * m;"), "ldclm");
}

TEST(early_work_leaves_loads_behind_their_checks) {
  // Without its value, a global is no object that has fields.
  CHECK_EQ(orderAfterEarlyWork("let q = m / a.x; return q + late.y * m;"), "ldklm");
  // The check of i has made the one of j superfluous.
  std::string start = "let xs = [m, a.y, m]; let i = int(m); if i < 1 { return 0.0; }"
                      "let j = i - 1;";
  CHECK_EQ(orderAfterEarlyWork(start + "let q = m / a.x; return xs[i] * q + xs[j] * m;",
                               {"gvn", "check-elimination"}), "lkldklmlm");
}

TEST(pairs_leave_what_has_to_stay_single) {
  for (std::string body : {
           "a.x = b.x; print(a.x); a.y = b.y;",       // somebody looks in between
           "a.x = b.y; a.y = b.x;",                   // the second may read what the first wrote
           "a.x = b.x; a.y = b.x * b.y;",             // the same
           "a.x = a.x + b.x; a.z = a.z + b.z;",       // no neighbours
           "a.x = a.x + b.x; a.y = a.y - b.y;",       // nothing in common
           "let x = b.x * m; a.x = x; a.y = x * m;",  // one needs the other
           "a.x = m; a.y = b.z;",                     // not worth it
       }) {
    CHECK_EQ(pairsIn(withVectors(body)), 0u);
  }
}
