// The functions of the runtime library that compiled programs call. The native back
// end and the library both build on this one list, so they cannot disagree.
#pragma once

#include <cstdint>
#include <string_view>

namespace loonie::runtime {

// How a value travels: i = int, bool or 64 raw bits, f = float, r = reference.
//
// X(enumerator, symbol, result, parameters, may collect garbage)
#define LOONIE_RUNTIME(X)                                            \
  X(PrintInt, "loonie_print_int", "", "i", false)                    \
  X(PrintFloat, "loonie_print_float", "", "f", false)                \
  X(PrintBool, "loonie_print_bool", "", "i", false)                  \
  X(PrintString, "loonie_print_string", "", "r", false)              \
  X(PrintChar, "loonie_print_char", "", "i", false)                  \
  X(Clock, "loonie_clock", "f", "", false)                           \
  /* These report an error and never return */                       \
  X(FailZero, "loonie_fail_zero", "", "", false)                     \
  X(FailFits, "loonie_fail_fits", "", "f", false)

enum class Fn : uint8_t {
#define X(name, symbol, result, params, collects) name,
  LOONIE_RUNTIME(X)
#undef X
};

struct FnInfo {
  std::string_view name;
  std::string_view symbol;
  std::string_view result;
  std::string_view params;
  bool mayCollect;
};

inline const FnInfo& info(Fn fn) {
  static constexpr FnInfo all[] = {
#define X(name, symbol, result, params, collects) {#name, symbol, result, params, collects},
      LOONIE_RUNTIME(X)
#undef X
  };
  return all[static_cast<int>(fn)];
}

}  // namespace loonie::runtime
