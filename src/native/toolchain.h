// Calls the system's assembler and linker, and runs programs. This is the only part
// of the back end that needs an operating system.
#pragma once

#include <filesystem>
#include <string>
#include <vector>

namespace loonie::native {

// Turns assembly into a program. Throws std::runtime_error if a tool fails. On macOS, debug
// information goes into a folder next to the program, with .dSYM behind its name.
void assembleAndLink(const std::string& assembly, const std::filesystem::path& output,
                     bool debugInfo = false);

// Runs a program with this process's input and output. Returns its exit code, or 128
// plus the signal number if a signal stopped it, as a shell does.
int runProgram(const std::vector<std::string>& command);

// A directory that is deleted at the end.
class TemporaryDirectory {
 public:
  TemporaryDirectory();
  ~TemporaryDirectory();
  TemporaryDirectory(const TemporaryDirectory&) = delete;
  TemporaryDirectory& operator=(const TemporaryDirectory&) = delete;

  const std::filesystem::path& path() const { return path_; }

 private:
  std::filesystem::path path_;
};

}  // namespace loonie::native
