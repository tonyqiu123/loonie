// The heap of a compiled program.
#pragma once

#include <string>
#include <vector>

#include "heap.h"

namespace loonie::runtime {

// Creates the heap and everything that has to exist before the program starts.
void startHeap();
Heap& programHeap();

// What was behind the name of the program on the command line. In runtime.cpp.
std::vector<std::string> programArguments();

}  // namespace loonie::runtime
