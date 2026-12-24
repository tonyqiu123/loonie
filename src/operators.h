// The operators, which both trees share.
#pragma once

#include <string_view>

namespace loonie {

enum class UnaryOp { Negate, Not };
enum class BinaryOp { Add, Sub, Mul, Div, Mod, Eq, Ne, Lt, Le, Gt, Ge, And, Or };

std::string_view spelling(UnaryOp op);
std::string_view spelling(BinaryOp op);

inline bool isComparison(BinaryOp op) { return op >= BinaryOp::Eq && op <= BinaryOp::Ge; }

}  // namespace loonie
