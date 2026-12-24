// Buffered standard output for compiled programs.
#pragma once

#include <string_view>

namespace loonie::runtime {

void write(std::string_view text);
void flush();

}  // namespace loonie::runtime
