// The list of optimization passes and the order they run in.
#pragma once

#include <functional>
#include <set>
#include <string>
#include <string_view>

#include "ir/ir.h"

namespace loonie::opt {

struct PassOptions {
  bool optimize = true;            // false: only what the back end cannot do without
  std::set<std::string> disabled;  // names of single passes to leave out
  bool keepVariables = false;      // for debuggers, and only without `optimize`
  // About the processor, see native::Target.
  bool comparesPairsOfInts = true;  // with one instruction
  bool gainsFromEarlyWork = true;
  int pairRegisters = 32;  // for pairs of numbers
  // Called once with the freshly built module and once after every pass. The dumps
  // and the stage explorer use it.
  std::function<void(std::string_view pass, const ir::Module&)> observer;
  // Runs the verifier after every pass and throws std::logic_error if it finds a problem.
  bool verify = false;
};

void run(ir::Module& module, const PassOptions& options);

// The names that `disabled` can contain.
const std::set<std::string>& passNames();

}  // namespace loonie::opt
