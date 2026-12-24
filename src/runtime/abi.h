// The functions of the runtime library that compiled programs call. The native back
// end and the library both build on this one list, so they cannot disagree.
#pragma once

#include <cstdint>
#include <string>
#include <string_view>

namespace loonie::runtime {

// How a value travels: i = int or bool, f = float, r = reference, v = the 64 bits of
// any value. c = a constant that belongs to the failed check.
enum Property : unsigned {
  kCollects = 1,  // it may collect garbage
  kEffect = 2,    // it prints, changes something or can fail, so the call must stay even
                  // if nobody uses its result
  kRare = 4,      // it is only called now and then, from the middle of fast code. So the
                  // call goes through a stub that keeps all registers, see native/emit.cpp
};

// X(enumerator, symbol without "loonie_", result, parameters, properties)
#define LOONIE_RUNTIME(X)                                                                   \
  X(PrintInt, "print_int", "", "i", kEffect)                                                \
  X(PrintFloat, "print_float", "", "f", kEffect)                                            \
  X(PrintBool, "print_bool", "", "i", kEffect)                                              \
  X(PrintString, "print_string", "", "r", kEffect)                                          \
  X(PrintChar, "print_char", "", "i", kEffect)                                              \
  X(PrintValue, "print_value", "", "vi", kEffect) /* value, type */                         \
  X(ToString, "to_string", "r", "vi", kCollects) /* value, type */                          \
  X(StringEqual, "string_equal", "i", "rr", 0)                                              \
  X(StringConcat, "string_concat", "r", "rr", kCollects)                                    \
  /* A string that a loop builds: its owner, data and length. Grow makes room for so many */ \
  /* bytes more and returns the buffer, Fill appends a string and returns the owner */      \
  X(StringGrow, "string_grow", "r", "riii", kCollects | kRare)                              \
  X(StringFill, "string_fill", "r", "riir", kEffect)                                        \
  X(StringFinish, "string_finish", "r", "rii", kCollects)                                   \
  X(SliceString, "slice_string", "r", "rii", kCollects | kEffect) /* whole, from, to */     \
  X(SliceArray, "slice_array", "r", "rii", kCollects | kEffect)                             \
  /* New objects. The caller fills them in before anything else can happen */               \
  X(Allocate, "allocate", "r", "ii", kCollects) /* size, header */                          \
  X(NewArray, "new_array", "r", "ii", kCollects) /* length, ItemKind */                     \
  X(FilledArray, "filled_array", "r", "vii", kCollects | kEffect) /* item, then as above */ \
  X(GrowArray, "grow_array", "", "r", kCollects | kEffect | kRare)                          \
  X(Clock, "clock", "f", "", 0)                                                             \
  /* A function of library.h: its number, and the arguments, filled up with zeros. There */ \
  /* is one entry for each way in which a result travels */                                 \
  X(LibraryInt, "library_int", "i", "ivvvv", kCollects | kEffect)                           \
  X(LibraryFloat, "library_float", "f", "ivvvv", kCollects | kEffect)                       \
  X(LibraryRef, "library_ref", "r", "ivvvv", kCollects | kEffect)                           \
  /* These report an error and never return */                                              \
  X(FailZero, "fail_zero", "", "", kEffect)                                                 \
  X(FailFits, "fail_fits", "", "f", kEffect)                                                \
  X(FailChar, "fail_char", "", "i", kEffect)                                                \
  X(FailIndex, "fail_index", "", "ii", kEffect) /* index, length */                         \
  X(FailStringIndex, "fail_string_index", "", "ii", kEffect)                                \
  X(FailEmpty, "fail_empty", "", "", kEffect)                                               \
  X(FailReadNil, "fail_read_nil", "", "", kEffect)                                          \
  X(FailWriteNil, "fail_write_nil", "", "", kEffect)                                        \
  X(FailGlobal, "fail_global", "", "c", kEffect) /* which one */                            \
  X(FailGlobalSet, "fail_global_set", "", "c", kEffect)

enum class Fn : uint8_t {
#define X(name, symbol, result, params, properties) name,
  LOONIE_RUNTIME(X)
#undef X
};

constexpr int kFnCount = 0
#define X(...) +1
    LOONIE_RUNTIME(X)
#undef X
    ;

struct FnInfo {
  std::string_view name;
  std::string_view symbol;
  std::string_view result;
  std::string_view params;
  unsigned properties;

  bool mayCollect() const { return properties & kCollects; }
  bool hasEffect() const { return properties & kEffect; }
  bool isRare() const { return properties & kRare; }
  std::string stub() const { return std::string(symbol) + "_stub"; }
};

inline const FnInfo& info(Fn fn) {
  static constexpr FnInfo all[] = {
#define X(name, symbol, result, params, properties) \
  {#name, "loonie_" symbol, result, params, properties},
      LOONIE_RUNTIME(X)
#undef X
  };
  return all[static_cast<int>(fn)];
}

}  // namespace loonie::runtime
