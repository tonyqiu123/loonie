#include "huge_pages.h"

#ifdef __linux__
#include <sys/mman.h>
#include <unistd.h>

#include <cstdint>
#endif

namespace loonie {

#ifdef __linux__
void useHugePages(void* memory, size_t bytes) {
  if (bytes < kHugePage) return;
  // Whole small pages, and also those at the ends: realloc() moves a mapping without copying it
  // only if all of it has the same settings.
  static const uintptr_t kPage = sysconf(_SC_PAGESIZE);
  uintptr_t start = reinterpret_cast<uintptr_t>(memory) & ~(kPage - 1);
  uintptr_t end = reinterpret_cast<uintptr_t>(memory) + bytes;
  // If the system cannot do it, nothing changes but the speed.
  madvise(reinterpret_cast<void*>(start), end - start, MADV_HUGEPAGE);
}
#else
void useHugePages(void*, size_t) {}
#endif

}  // namespace loonie
