#include <string>
#include <utility>
#include <vector>

#include "native/x64_length.h"
#include "native/x64_places.h"
#include "test.h"

using namespace loonie;

// What the assembler makes of them.
TEST(x64_knows_the_length_of_instructions) {
  std::vector<std::pair<const char*, int>> known = {
      {"push rbp", 1},
      {"ret", 1},
      {"cqo", 2},
      {"call loonie_fn_0_f", 5},
      {"call r11", 3},
      {"xor eax, eax", 2},
      {"xor r8d, r8d", 3},
      {"mov edx, 7", 5},
      {"mov r9d, 7", 6},
      {"mov rax, -1", 7},
      {"movabs rax, 81985529216486895", 10},
      {"mov rcx, rdx", 3},
      {"add rax, 100", 4},
      {"add rax, 1000", 6},
      {"add rcx, 1000", 7},
      {"test r8, r8", 3},
      {"imul rcx, rdx", 4},
      {"imul rcx, rdx, 10", 4},
      {"imul rcx, rdx, 1000", 7},
      {"imul rbx", 3},
      {"sar rcx, 1", 3},
      {"sar rcx, 17", 4},
      {"sar rcx, cl", 3},
      {"cmovl rax, r8", 4},
      {"setl al", 3},
      {"setl sil", 4},
      {"movzx eax, al", 3},
      {"movzx ecx, byte ptr [r12 + rcx*1]", 5},
      {"mov rax, qword ptr [rbx + 24]", 4},
      {"mov rax, qword ptr [r12 + 24]", 5},
      {"mov rax, qword ptr [rbx + 0]", 3},
      {"mov rax, qword ptr [r13 + 0]", 4},
      {"mov rax, qword ptr [rbx + r8*8 - 8]", 5},
      {"mov rax, qword ptr [rsp + 200]", 8},
      {"mov rax, qword ptr [rip + loonie_runs + 16]", 7},
      {"mov qword ptr [rbx + 8], 0", 8},
      {"mov byte ptr [rbx + r8*1], 0", 5},
      {"mov byte ptr [rbx + rcx*1], sil", 4},
      {"lea rax, [rdi + rsi*4]", 4},
      {"movsd xmm1, qword ptr [rax + r13*8]", 6},
      {"movupd xmmword ptr [rsp + 40], xmm9", 7},
      {"addsd xmm0, xmm1", 4},
      {"addsd xmm0, xmm9", 5},
      {"cmpltpd xmm1, xmm2", 5},
      {"cvtsi2sd xmm1, rax", 5},
      {"movq xmm1, rax", 5},
      {"movq xmm1, xmm2", 4},
      {"jl .Lblock_1_2", 2},
  };
  for (auto [instruction, length] : known) {
    CHECK_EQ(std::string(instruction) + " " + std::to_string(native::lengthOf(instruction)),
             std::string(instruction) + " " + std::to_string(length));
  }
}

namespace {

// What stands in front of `head:`, if the loop there consists of `body` and a jump of 2 bytes.
std::string placeOf(const std::vector<std::string>& body) {
  std::vector<ir::Line> lines = {{"f:"}, {"  push rbp"}, {"head:"}};
  for (const std::string& line : body) lines.push_back({line});
  for (const char* line : {"  jl head", "  ret", "cold:", "  ud2"}) lines.push_back({line});
  native::placeLoops(lines);
  std::string found;
  for (size_t i = 2; lines[i].text != "head:"; ++i) found += lines[i].text.substr(2) + "; ";
  return found;
}

// The same behind a jump and some instructions of 3 bytes.
std::string placeBehindJump(const std::vector<std::string>& body, size_t instructions = 2) {
  std::vector<ir::Line> lines = {{"f:"}, {"  jmp cold"}, {"before:"}};
  lines.insert(lines.end(), instructions, {"  mov rdx, rax"});
  lines.push_back({"head:"});
  for (const std::string& line : body) lines.push_back({line});
  for (const char* line : {"  jl head", "cold:", "  ret"}) lines.push_back({line});
  native::placeLoops(lines);
  std::string found;
  for (size_t i = 2; lines[i].text != "before:"; ++i) found += lines[i].text.substr(2) + "; ";
  return found;
}

std::vector<std::string> copies(size_t n, const std::string& line) {
  return std::vector<std::string>(n, line);
}

}  // namespace

TEST(x64_chooses_places_for_inner_loops) {
  const std::string three = "  add rax, rcx";
  // One that fits into a cache line does not cross into the next.
  CHECK_EQ(placeOf(copies(4, three)), ".p2align 6,,13; ");
  CHECK_EQ(placeOf(copies(20, three)), ".p2align 6,,61; ");
  // A longer one starts in the line.
  CHECK_EQ(placeOf(copies(21, three)), ".p2align 6; nop; .p2align 4; ");
  CHECK_EQ(placeOf(copies(36, three)), ".p2align 6; nop; .p2align 4; ");
  // The next one needs only two lines if it starts at 0 to 15.
  CHECK_EQ(placeOf(copies(37, three)), ".p2align 6,,48; ");

  // The way out can be too far away for a short jump.
  std::vector<std::string> leaves = copies(4, three);
  leaves.push_back("  je cold");
  CHECK_EQ(placeOf(leaves), ".p2align 6,,15; ");
  leaves.back() = "  je elsewhere";
  CHECK_EQ(placeOf(leaves), ".p2align 6,,19; ");

  // With several ways, only short ones.
  std::vector<std::string> ways = copies(10, three);
  ways.push_back("  je other");
  ways.push_back("other:");
  CHECK_EQ(placeOf(ways), ".p2align 6,,33; ");
  ways.insert(ways.end(), 15, three);
  CHECK_EQ(placeOf(ways), "");

  // Nobody runs what is behind an unconditional jump.
  CHECK_EQ(placeBehindJump(copies(4, three)), ".p2align 6; .space 58, 0x90; ");
  CHECK_EQ(placeBehindJump(copies(20, three)), ".p2align 6; .space 58, 0x90; ");
  CHECK_EQ(placeBehindJump(copies(21, three)), ".p2align 6; .space 22, 0x90; ");
  CHECK_EQ(placeBehindJump(copies(36, three)), ".p2align 6; .space 12, 0x90; ");
  CHECK_EQ(placeBehindJump(copies(4, three), 0), ".p2align 6; ");

  // Not the one around another loop.
  CHECK_EQ(placeOf({three, "inner:", three, "  jl inner"}), "");
}
