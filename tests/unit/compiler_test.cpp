#include "compile/compiler.h"

#include <sstream>

#include "peephole.h"
#include "session.h"
#include "test.h"

using namespace loonie;

namespace {

struct Compiled {
  explicit Compiled(const std::string& code, bool peephole = false) {
    session = std::make_unique<Session>(
        Options{.foldConstants = false, .removeDeadCode = false, .peephole = peephole}, out);
    session->compile(session->add("test", code));
  }

  const Proto& function(size_t i) const { return *session->program().functions.at(i); }

  // The opcodes of one function, separated by spaces.
  std::string ops(size_t i) const {
    std::string text;
    for (Instr in : function(i).code) {
      text += (text.empty() ? "" : " ") + std::string(opName(in.op()));
    }
    return text;
  }

  std::ostringstream out;
  std::unique_ptr<Session> session;
};

// The text once for every number below `count`, with the number in place of each #.
std::string repeat(int count, const std::string& text) {
  std::string all;
  for (int i = 0; i < count; ++i) {
    for (char c : text) all += c == '#' ? std::to_string(i) : std::string(1, c);
  }
  return all;
}

std::string errorOf(const std::string& code) {
  try {
    Compiled c(code);
    return "no error";
  } catch (const CompileError& error) {
    return error.diagnostics.front().message;
  }
}

Proto proto(std::vector<Instr> code, std::vector<bool> isTemporary) {
  Proto p;
  p.code = std::move(code);
  p.locs.resize(p.code.size());
  p.isTemporary = std::move(isTemporary);
  return p;
}

}  // namespace

TEST(instr_packs_operands) {
  Instr abc = Instr::abc(Op::ADD_I, 1, 254, 255);
  CHECK(abc.op() == Op::ADD_I);
  CHECK_EQ(int{abc.a()}, 1);
  CHECK_EQ(int{abc.b()}, 254);
  CHECK_EQ(int{abc.c()}, 255);
  CHECK_EQ(Instr::abc(Op::ADD_INT, 0, 0, -5).sc(), -5);
  CHECK_EQ(Instr::abx(Op::LOAD_INT, 7, -32768).sbx(), -32768);
  CHECK_EQ(int{Instr::abx(Op::LOAD_INT, 7, -32768).a()}, 7);
  CHECK_EQ(Instr::abx(Op::LOAD_CONST, 0, 65535).bx(), 65535);
  CHECK_EQ(Instr::jump(-8388608).distance(), -8388608);
  CHECK_EQ(Instr::jump(8388607).distance(), 8388607);
}

// Instructions have 8 or 16 bits for each number.
TEST(compiler_reports_what_does_not_fit) {
  CHECK_EQ(errorOf(repeat(256, "struct S# {} print(S#());")), "no error");
  CHECK_EQ(errorOf(repeat(257, "struct S# {} print(S#());")),
           "this program prints or creates too many different types");
  CHECK_EQ(errorOf(repeat(65536, "10#;")), "no error");
  CHECK_EQ(errorOf("let x = 0;" + repeat(70000, "x = 10#;")),
           "too many constants in this function");
  CHECK_EQ(errorOf(repeat(65536, "fn f#() {}")), "too many functions");
  std::string body = repeat(15000, "x = x * x;");
  CHECK_EQ(errorOf("let x = 1; if x > 0 { " + body + "}"), "no error");
  CHECK_EQ(errorOf("let x = 1; if x > 0 { " + body + body + "}"),
           "this function is too long for its jumps");
}

TEST(compiler_uses_variable_registers_directly) {
  Compiled c("fn f(a: int, b: int) -> int { return a + b; }");
  CHECK_EQ(c.ops(0), "ADD_I RETURN RETURN_VOID");
  Instr add = c.function(0).code[0];
  CHECK_EQ(int{add.b()}, 0);
  CHECK_EQ(int{add.c()}, 1);
}

TEST(compiler_turns_conditions_into_jumps) {
  Compiled c("fn f(a: bool, b: bool, c: bool) { if a && !b || c { f(a, b, c); } }");
  CHECK_EQ(c.ops(0), "JUMP_IF_FALSE JUMP_IF_FALSE JUMP_IF_FALSE CALL_FN ARGS RETURN_VOID");
}

TEST(compiler_copies_captures_unless_they_change) {
  Compiled copied("fn f(n: int) -> fn() -> int { return fn() -> int { return n; }; }");
  CHECK_EQ(copied.ops(0), "CLOSURE RETURN RETURN_VOID");
  Compiled shared("fn f(n: int) -> fn() -> int { return fn() -> int { n = n + 1; return n; }; }");
  CHECK_EQ(shared.ops(0), "NEW_CELL CLOSURE RETURN RETURN_VOID");
}

TEST(compiler_keeps_register_kinds_apart) {
  Compiled c("fn f(s: string, n: int) -> string {"
             "  { let a = n; let b = s; } { let c = s + s; let d = n * n; } return s; }");
  const Proto& f = c.function(0);
  // a and d share a register, and so do b and c. Neither pair mixes kinds.
  CHECK_EQ(f.registerCount, 4);
  CHECK_EQ(f.refRegisters.size(), 2u);   // s, and the one for b and c
  CHECK_EQ(f.clearOnEntry.size(), 1u);
}

TEST(compiler_makes_globals_only_when_shared) {
  Compiled c("let a = 1; let b = 2; fn f() -> int { return b; } print(a);");
  CHECK_EQ(c.session->program().globals.size(), 1u);
  CHECK_EQ(c.session->program().globals[0].name, "b");
}

TEST(peephole_adds_small_constants) {
  // r0 is a variable, r1 a temporary.
  Proto p = proto({Instr::abx(Op::LOAD_INT, 1, 3), Instr::abc(Op::SUB_I, 0, 0, 1),
                   Instr::abc(Op::RETURN_VOID)}, {false, true});
  runPeephole(p);
  CHECK_EQ(p.code.size(), 2u);
  CHECK(p.code[0].op() == Op::ADD_INT);
  CHECK_EQ(p.code[0].sc(), -3);

  Proto large = proto({Instr::abx(Op::LOAD_INT, 1, 128), Instr::abc(Op::ADD_I, 0, 0, 1),
                       Instr::abc(Op::RETURN_VOID)}, {false, true});
  runPeephole(large);
  CHECK_EQ(large.code.size(), 3u);
}

TEST(peephole_keeps_writes_to_variables) {
  Proto p = proto({Instr::abx(Op::LOAD_INT, 1, 3), Instr::abc(Op::ADD_I, 0, 0, 1),
                   Instr::abc(Op::RETURN_VOID)}, {false, false});
  runPeephole(p);
  CHECK_EQ(p.code.size(), 3u);
}

TEST(peephole_respects_jump_targets) {
  // The jump lands between LOAD_INT and ADD_I, so they must stay apart.
  Proto p = proto({Instr::abx(Op::JUMP_IF_TRUE, 0, 1), Instr::abx(Op::LOAD_INT, 1, 3),
                   Instr::abc(Op::ADD_I, 0, 0, 1), Instr::abc(Op::RETURN_VOID)}, {false, true});
  runPeephole(p);
  CHECK_EQ(p.code.size(), 4u);
}

TEST(peephole_fixes_jumps_after_removing_code) {
  Compiled c("fn f(n: int, end: int) -> int { while n < end { n = n + 1; } return n; }", true);
  CHECK_EQ(c.ops(0), "JUMP ADD_INT JUMP_LT_I JUMP RETURN");
  const auto& code = c.function(0).code;
  CHECK_EQ(0 + 1 + code[0].distance(), 2);  // to the test
  CHECK_EQ(3 + 1 + code[3].distance(), 1);  // back to the body
}

TEST(peephole_drops_unreachable_code) {
  Compiled c("fn f(a: bool) -> int { if a { return 1; } else { return 2; } }", true);
  CHECK_EQ(c.ops(0), "JUMP_IF_FALSE LOAD_INT RETURN LOAD_INT RETURN");
}
