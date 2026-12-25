// Memory in large pieces.
//
// The system hands out memory in pages of 4 KB, each one when it is first used. That takes about
// a microsecond every time, and the processor remembers the places of only a few thousand pages.
// Linux also has pages of 2 MB, but on most systems it gives them only to those who ask.
#pragma once

#include <cstddef>

namespace loonie {

#ifdef __linux__
constexpr size_t kHugePage = size_t{2} << 20;
#else
constexpr size_t kHugePage = 0;  // there are none
#endif

// Asks for such pages for this memory, if it is large enough for one.
void useHugePages(void* memory, size_t bytes);

}  // namespace loonie
