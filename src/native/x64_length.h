// How many bytes an instruction for x86-64 takes.
#pragma once

#include <string_view>

namespace loonie::native {

// The assembler knows the length of a loop only when it is too late to choose a place for it. So
// this works it out from the text of an instruction, for the forms that X64Emitter writes. Jumps
// count as short ones, with 2 bytes.
int lengthOf(std::string_view instruction);

}  // namespace loonie::native
