// The functions of the runtime library that compiled programs call. The native back
// end and the library both build on this one list, so they cannot disagree.
#pragma once

#include <cstdint>
#include <string_view>

namespace loonie::runtime {

// How a value travels: i = int or bool, f = float, r = reference, v = the 64 bits of
// any value. c = a constant that belongs to the failed check.
//
// X(enumerator, symbol, result, parameters, may collect garbage)
#define LOONIE_RUNTIME(X)                                            \
  X(PrintInt, "loonie_print_int", "", "i", false)                    \
  X(PrintFloat, "loonie_print_float", "", "f", false)                \
  X(PrintBool, "loonie_print_bool", "", "i", false)                  \
  X(PrintString, "loonie_print_string", "", "r", false)              \
  X(PrintChar, "loonie_print_char", "", "i", false)                  \
  X(PrintValue, "loonie_print_value", "", "vi", false) /* value, type */ \
  X(ToString, "loonie_to_string", "r", "vi", true) /* value, type */ \
  X(StringEqual, "loonie_string_equal", "i", "rr", false)            \
  X(StringConcat, "loonie_string_concat", "r", "rr", true)           \
  X(SliceString, "loonie_slice_string", "r", "rii", true)            \
  X(SliceArray, "loonie_slice_array", "r", "rii", true)              \
  /* New objects. The caller fills them in before anything else can happen */ \
  X(NewStruct, "loonie_new_struct", "r", "i", true) /* type */       \
  X(NewArray, "loonie_new_array", "r", "ii", true) /* length, items are references */ \
  X(NewCell, "loonie_new_cell", "r", "i", true) /* value is a reference */ \
  X(NewClosure, "loonie_new_closure", "r", "r", true) /* static closure to copy */ \
  X(FilledArray, "loonie_filled_array", "r", "vii", true) /* item, length, is reference */ \
  X(GrowArray, "loonie_grow_array", "", "r", true)                   \
  X(Clock, "loonie_clock", "f", "", false)                           \
  /* These report an error and never return */                       \
  X(FailZero, "loonie_fail_zero", "", "", false)                     \
  X(FailFits, "loonie_fail_fits", "", "f", false)                    \
  X(FailChar, "loonie_fail_char", "", "i", false)                    \
  X(FailIndex, "loonie_fail_index", "", "ii", false) /* index, length */ \
  X(FailStringIndex, "loonie_fail_string_index", "", "ii", false)    \
  X(FailEmpty, "loonie_fail_empty", "", "", false)                   \
  X(FailReadNil, "loonie_fail_read_nil", "", "", false)              \
  X(FailWriteNil, "loonie_fail_write_nil", "", "", false)            \
  X(FailGlobal, "loonie_fail_global", "", "c", false) /* which one */ \
  X(FailGlobalSet, "loonie_fail_global_set", "", "c", false)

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
