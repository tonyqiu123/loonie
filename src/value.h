// A run-time value: 64 bits with no type tag. The checker has already proved
// what every value is, so the VM never asks. Bools are 0 or 1, nil is 0, and a char is
// its byte, 0 to 255.
#pragma once

#include <bit>
#include <cstdint>
#include <string>

namespace loonie {

struct Object;

class Value {
 public:
  Value() = default;
  static Value ofInt(int64_t i) { return Value(std::bit_cast<uint64_t>(i)); }
  static Value ofFloat(double d) { return Value(std::bit_cast<uint64_t>(d)); }
  static Value ofBool(bool b) { return Value(b ? 1 : 0); }
  static Value ofRef(Object* o) { return Value(reinterpret_cast<uintptr_t>(o)); }

  uint64_t bits() const { return bits_; }
  int64_t asInt() const { return std::bit_cast<int64_t>(bits_); }
  double asFloat() const { return std::bit_cast<double>(bits_); }
  bool asBool() const { return bits_ != 0; }
  Object* asRef() const { return reinterpret_cast<Object*>(static_cast<uintptr_t>(bits_)); }
  template <typename T>
  T* as() const { return static_cast<T*>(asRef()); }

 private:
  explicit Value(uint64_t bits) : bits_(bits) {}
  uint64_t bits_ = 0;
};
static_assert(sizeof(Value) == 8);

// The way print shows a float.
std::string floatToString(double value);

// Integer arithmetic wraps around on overflow. Signed overflow is undefined in
// C++, so the work is done on unsigned numbers. The constant folder and the VM
// both call these, so a folded result always equals the one computed at run time.
inline int64_t wrapAdd(int64_t a, int64_t b) {
  return static_cast<int64_t>(static_cast<uint64_t>(a) + static_cast<uint64_t>(b));
}
inline int64_t wrapSub(int64_t a, int64_t b) {
  return static_cast<int64_t>(static_cast<uint64_t>(a) - static_cast<uint64_t>(b));
}
inline int64_t wrapMul(int64_t a, int64_t b) {
  return static_cast<int64_t>(static_cast<uint64_t>(a) * static_cast<uint64_t>(b));
}
// Both need b != 0. Dividing the smallest int by -1 overflows, so -1 is special.
inline int64_t wrapDiv(int64_t a, int64_t b) { return b == -1 ? wrapSub(0, a) : a / b; }
inline int64_t wrapMod(int64_t a, int64_t b) { return b == -1 ? 0 : a % b; }

// Only the low 6 bits of a shift count matter, as on the CPUs this runs on. Shifting
// by 64 or more is undefined in C++.
inline int64_t shiftLeft(int64_t a, int64_t b) {
  return static_cast<int64_t>(static_cast<uint64_t>(a) << (b & 63));
}
inline int64_t shiftRight(int64_t a, int64_t b) { return a >> (b & 63); }
inline int64_t shiftRightZero(int64_t a, int64_t b) {
  return static_cast<int64_t>(static_cast<uint64_t>(a) >> (b & 63));
}

}  // namespace loonie
