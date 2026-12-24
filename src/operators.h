// The operators, which both trees share.
#pragma once

#include <string_view>

namespace loonie {

enum class UnaryOp { Negate, Not, BitNot };

// ShiftRight keeps the sign, ShiftRightZero fills with zeros. The comparisons are
// together, see isComparison.
#define LOONIE_BINARY_OPERATORS(X) \
  X(Add, "+")                      \
  X(Sub, "-")                      \
  X(Mul, "*")                      \
  X(Div, "/")                      \
  X(Mod, "%")                      \
  X(BitAnd, "&")                   \
  X(BitOr, "|")                    \
  X(BitXor, "^")                   \
  X(ShiftLeft, "<<")               \
  X(ShiftRight, ">>")              \
  X(ShiftRightZero, ">>>")         \
  X(Eq, "==")                      \
  X(Ne, "!=")                      \
  X(Lt, "<")                       \
  X(Le, "<=")                      \
  X(Gt, ">")                       \
  X(Ge, ">=")                      \
  X(And, "&&")                     \
  X(Or, "||")

enum class BinaryOp {
#define X(name, text) name,
  LOONIE_BINARY_OPERATORS(X)
#undef X
};

std::string_view spelling(UnaryOp op);
std::string_view spelling(BinaryOp op);

inline bool isComparison(BinaryOp op) { return op >= BinaryOp::Eq && op <= BinaryOp::Ge; }

}  // namespace loonie
