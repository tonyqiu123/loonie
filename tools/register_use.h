// Which registers each bytecode instruction reads and writes, and which hold a
// value that is still needed after it. The playground draws a chart from this.
#pragma once

#include <vector>

#include "bytecode.h"

namespace loonie {

struct RegisterUse {
  std::vector<Reg> reads;
  std::vector<Reg> writes;
  std::vector<Reg> liveAfter;  // sorted; some later instruction may read them
};

// One entry per instruction of the function.
std::vector<RegisterUse> registerUse(const Proto& proto, const Program& program);

}  // namespace loonie
