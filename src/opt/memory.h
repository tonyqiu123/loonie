// What the optimizer knows about memory: which kind of location an instruction
// reads or writes. Two instructions with different kinds never touch the same word,
// because the language has no way to look at an int field as anything else.
#pragma once

#include <map>
#include <tuple>
#include <vector>

#include "ir/ir.h"

namespace loonie::opt {

class MemoryKinds {
 public:
  explicit MemoryKinds(const ir::Function& function);

  int count() const { return static_cast<int>(kinds_.size()); }

  // The kind that a read or a write with one location touches, or -1.
  int of(const ir::Instr& instr) const;

  // Whether `instr` can change words of this kind, counting what the functions do that
  // it calls.
  bool mayWrite(const ir::Instr& instr, int kind) const;

 private:
  // The opcode of the read, the type of the struct or the items, and the field or
  // variable.
  using Key = std::tuple<ir::Op, const Type*, int64_t>;
  static bool keyOf(const ir::Instr& instr, Key& key);

  std::map<Key, int> kinds_;
};

}  // namespace loonie::opt
