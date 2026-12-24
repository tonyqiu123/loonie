// Calls the system's assembler and linker, and runs programs. This is the only part
// of the back end that needs an operating system.
#pragma once

#include <sys/types.h>

#include <filesystem>
#include <string>
#include <vector>

namespace loonie::native {

// Turns assembly into a program. Throws std::runtime_error if a tool fails. On macOS, debug
// information goes into a folder next to the program, with .dSYM behind its name.
void assembleAndLink(const std::string& assembly, const std::filesystem::path& output,
                     bool debugInfo = false);

// This process goes on as the program and never returns. A child would still run after somebody
// has killed this process, for ever if it is an endless loop.
[[noreturn]] void becomeProgram(const std::vector<std::string>& command);

// A directory for this process and those that it starts or becomes. It is deleted at the end,
// even if they are killed: a small process waits for that. It knows that they are gone when the
// last one has closed its end of a pipe, which each inherits.
class TemporaryDirectory {
 public:
  TemporaryDirectory();
  ~TemporaryDirectory();
  TemporaryDirectory(const TemporaryDirectory&) = delete;
  TemporaryDirectory& operator=(const TemporaryDirectory&) = delete;

  const std::filesystem::path& path() const { return path_; }

 private:
  std::filesystem::path path_;
  int pipe_;
  pid_t helper_;
};

}  // namespace loonie::native
