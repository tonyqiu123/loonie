#include "native/x64_length.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstdint>
#include <optional>
#include <vector>

namespace loonie::native {
namespace {

std::vector<std::string_view> splitOperands(std::string_view text) {
  std::vector<std::string_view> operands;
  while (!text.empty()) {
    size_t comma = text.find(", ");
    operands.push_back(text.substr(0, comma));
    text = comma == std::string_view::npos ? "" : text.substr(comma + 2);
  }
  return operands;
}

std::optional<int64_t> numberIn(std::string_view text) {
  int64_t value = 0;
  auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
  if (error != std::errc() || end != text.data() + text.size()) return std::nullopt;
  return value;
}

bool isByte(int64_t value) { return value == static_cast<int8_t>(value); }
bool isMemory(std::string_view operand) { return operand.ends_with(']'); }

// Registers with a number from 8 on: r8, r12d, r9b, xmm8.
bool isHigh(std::string_view reg) {
  if (reg.starts_with("xmm")) return reg.size() > 4 || reg[3] >= '8';
  return reg.size() > 1 && reg[0] == 'r' && reg[1] >= '0' && reg[1] <= '9';
}

// What an operand in memory needs besides the byte that every operand has.
struct Place {
  int bytes = 0;
  bool hasHigh = false;  // needs a prefix for one of its registers
};

// Such as "qword ptr [rax + r13*8 - 16]".
Place placeOf(std::string_view operand) {
  std::string_view inside = operand.substr(operand.find('[') + 1);
  inside.remove_suffix(1);
  if (inside.starts_with("rip")) return {.bytes = 4};
  Place place;
  size_t end = inside.find(' ');
  std::string_view base = inside.substr(0, end);
  bool hasIndex = false;
  int64_t distance = 0;
  while (end != std::string_view::npos) {
    std::string_view rest = inside.substr(end + 3);  // behind " + " or " - "
    end = rest.find(' ');
    std::string_view part = rest.substr(0, end);
    if (auto number = numberIn(part)) {
      distance = *number;  // the longest negative one is a byte shorter, which is no matter
    } else {
      hasIndex = true;
      place.hasHigh |= isHigh(part.substr(0, part.find('*')));
    }
    inside = rest;
  }
  place.hasHigh |= isHigh(base);
  if (hasIndex || base == "rsp" || base == "r12") place.bytes += 1;
  if (distance != 0 || base == "rbp" || base == "r13") place.bytes += isByte(distance) ? 1 : 4;
  return place;
}

// Prefixes, the code itself, and the byte that names the operands. A prefix that is there only for
// high registers is not in it.
struct Form {
  std::string_view name;
  int bytes;
};
constexpr std::array kForms = {
    Form{"movsd", 4},     Form{"movupd", 4},     Form{"movapd", 4},     Form{"xorpd", 4},
    Form{"ucomisd", 4},   Form{"unpcklpd", 4},   Form{"unpckhpd", 4},   Form{"addsd", 4},
    Form{"subsd", 4},     Form{"mulsd", 4},      Form{"divsd", 4},      Form{"sqrtsd", 4},
    Form{"addpd", 4},     Form{"subpd", 4},      Form{"mulpd", 4},      Form{"divpd", 4},
    Form{"sqrtpd", 4},    Form{"maxpd", 4},      Form{"minpd", 4},      Form{"paddq", 4},
    Form{"psubq", 4},     Form{"pand", 4},       Form{"por", 4},        Form{"pxor", 4},
    Form{"pcmpeqb", 4},   Form{"pcmpeqd", 4},    Form{"pminub", 4},     Form{"psadbw", 4},
    Form{"movd", 4},      Form{"punpcklbw", 4},  Form{"punpcklwd", 4},  Form{"punpcklqdq", 4},
    Form{"punpckhqdq", 4}, Form{"cmpltpd", 5},   Form{"cmplepd", 5},    Form{"cmpeqpd", 5},
    Form{"pshufd", 5},
};

int lengthOfFloats(int bytes, const std::vector<std::string_view>& operands) {
  bool hasHigh = false;
  for (std::string_view operand : operands) {
    Place place = isMemory(operand) ? placeOf(operand) : Place{.hasHigh = isHigh(operand)};
    bytes += place.bytes;
    hasHigh |= place.hasHigh;
  }
  return bytes + hasHigh;
}

}  // namespace

int lengthOf(std::string_view instruction) {
  instruction.remove_prefix(std::min(instruction.find_first_not_of(' '), instruction.size()));
  size_t space = instruction.find(' ');
  std::string_view op = instruction.substr(0, space);
  std::vector<std::string_view> operands;
  if (space != std::string_view::npos) operands = splitOperands(instruction.substr(space + 1));

  if (operands.empty()) return op == "cqo" || op == "ud2" ? 2 : 1;
  if (op == "push" || op == "pop") return isHigh(operands[0]) ? 2 : 1;
  if (op[0] == 'j') return 2;
  if (op == "call") {
    bool isRegister = operands[0][0] == 'r' && operands[0].size() <= 3;
    return isRegister ? 2 + isHigh(operands[0]) : 5;
  }

  auto form = std::ranges::find(kForms, op, &Form::name);
  if (form != kForms.end()) return lengthOfFloats(form->bytes, operands);
  if (op == "cvtsi2sd" || op == "cvttsd2si") return 5;
  if (op == "movq") {
    bool isBetweenFloats = operands[0].starts_with("xmm") && operands[1].starts_with("xmm");
    return isBetweenFloats ? lengthOfFloats(4, operands) : 5;
  }
  if (op == "movabs") return 10;

  // Ints. Those of 64 bits always need the prefix.
  bool isWide = false, needsPrefix = false;
  int bytes = 2;
  for (std::string_view operand : operands) {
    if (isMemory(operand)) {
      Place place = placeOf(operand);
      bytes += place.bytes;
      isWide |= operand.starts_with("qword");
      needsPrefix |= place.hasHigh;
    } else if (!numberIn(operand)) {
      isWide |= operand[0] == 'r' && !operand.ends_with('d') && !operand.ends_with('b');
      // The low bytes of these four are not in the oldest instructions.
      needsPrefix |= isHigh(operand) || operand == "sil" || operand == "dil" || operand == "bpl" ||
                     operand == "spl";
    }
  }
  bytes += isWide || needsPrefix;
  if (op.starts_with("cmov") || op.starts_with("set") || op == "movzx") return bytes + 1;
  if (op == "imul" && operands.size() == 2) return bytes + 1;

  std::optional<int64_t> number = numberIn(operands.back());
  if (!number) return bytes;
  if (op == "shl" || op == "sar" || op == "shr") return bytes + (*number != 1);
  if (op == "mov") {
    if (operands[0].starts_with("byte")) return bytes + 1;
    // There is a shorter form for registers of 32 bits.
    return bytes + 4 - (!isWide && !isMemory(operands[0]));
  }
  if (isByte(*number)) return bytes + 1;
  bool hasShortForm = op != "imul" && (operands[0] == "rax" || operands[0] == "eax");
  return bytes + 4 - hasShortForm;
}

}  // namespace loonie::native
