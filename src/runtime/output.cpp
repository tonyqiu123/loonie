#include "runtime/output.h"

#include <unistd.h>

#include <cstring>

namespace loonie::runtime {
namespace {

char buffer[1 << 16];
size_t used = 0;

void writeAll(const char* data, size_t size) {
  while (size > 0) {
    ssize_t written = ::write(STDOUT_FILENO, data, size);
    if (written <= 0) return;  // nobody is listening any more
    data += written;
    size -= written;
  }
}

}  // namespace

void write(std::string_view text) {
  if (text.size() > sizeof buffer - used) {
    flush();
    if (text.size() > sizeof buffer) return writeAll(text.data(), text.size());
  }
  std::memcpy(buffer + used, text.data(), text.size());
  used += text.size();
  // Somebody watching wants to see each line when it is printed.
  static const bool interactive = isatty(STDOUT_FILENO);
  if (interactive && text.ends_with('\n')) flush();
}

void flush() {
  writeAll(buffer, used);
  used = 0;
}

}  // namespace loonie::runtime
