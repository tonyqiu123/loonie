#include "operators.h"

namespace loonie {

std::string_view spelling(UnaryOp op) { return op == UnaryOp::Negate ? "-" : "!"; }

std::string_view spelling(BinaryOp op) {
  constexpr std::string_view names[] = {"+", "-",  "*", "/",  "%",  "==", "!=",
                                        "<", "<=", ">", ">=", "&&", "||"};
  return names[static_cast<int>(op)];
}

}  // namespace loonie
