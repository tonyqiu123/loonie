#include "operators.h"

namespace loonie {

std::string_view spelling(UnaryOp op) {
  switch (op) {
    case UnaryOp::Negate: return "-";
    case UnaryOp::Not: return "!";
    case UnaryOp::BitNot: return "~";
  }
  return "";
}

std::string_view spelling(BinaryOp op) {
  constexpr std::string_view names[] = {
#define X(name, text) text,
      LOONIE_BINARY_OPERATORS(X)
#undef X
  };
  return names[static_cast<int>(op)];
}

}  // namespace loonie
