#include "native/toolchain.h"

#include <signal.h>
#include <spawn.h>
#include <stdlib.h>
#include <sys/wait.h>
#include <unistd.h>

#include <atomic>
#include <cerrno>
#include <cstring>
#include <fstream>
#include <stdexcept>

#if defined(__APPLE__)
#include <mach-o/dyld.h>
#endif

extern char** environ;

namespace loonie::native {
namespace {

namespace fs = std::filesystem;

fs::path executablePath() {
#if defined(__APPLE__)
  char buffer[4096];
  uint32_t size = sizeof buffer;
  if (_NSGetExecutablePath(buffer, &size) != 0) throw std::runtime_error("path too long");
  return fs::canonical(buffer);
#else
  return fs::canonical("/proc/self/exe");
#endif
}

// The runtime library is next to the compiler, or in ../lib once it is installed.
fs::path runtimeLibrary() {
  fs::path directory = executablePath().parent_path();
  for (const fs::path& place : {directory, directory.parent_path() / "lib"}) {
    fs::path library = place / "libloonie_runtime.a";
    if (fs::exists(library)) return library;
  }
  throw std::runtime_error("cannot find libloonie_runtime.a next to the compiler");
}

std::atomic<pid_t> runningChild = 0;
std::atomic<int> receivedSignal = 0;

extern "C" void passOn(int signal) {
  receivedSignal = signal;
  if (pid_t child = runningChild) kill(child, signal);
}

// While this exists, a signal that asks this process to stop goes to the child, too. The
// child then ends, and with it the wait for it, so temporary files are still deleted.
// Without this, the child would go on alone, for ever if it is an endless loop.
class SignalsForChild {
 public:
  SignalsForChild() {
    receivedSignal = 0;
    for (size_t i = 0; i < std::size(kSignals); ++i) {
      sigaction(kSignals[i], nullptr, &before_[i]);
      if (before_[i].sa_handler == SIG_IGN) continue;  // under nohup, for example
      struct sigaction action = {};
      action.sa_handler = passOn;
      sigaction(kSignals[i], &action, nullptr);
    }
  }
  ~SignalsForChild() {
    runningChild = 0;
    for (size_t i = 0; i < std::size(kSignals); ++i) sigaction(kSignals[i], &before_[i], nullptr);
  }

  void setChild(pid_t child) {
    runningChild = child;
    if (int signal = receivedSignal) kill(child, signal);  // it came before there was a child
  }

 private:
  static constexpr int kSignals[] = {SIGHUP, SIGINT, SIGTERM};
  struct sigaction before_[std::size(kSignals)];
};

}  // namespace

void assembleAndLink(const std::string& assembly, const fs::path& output,
                     [[maybe_unused]] bool debugInfo) {
  TemporaryDirectory directory;
  fs::path file = directory.path() / "program.s";
  std::ofstream(file, std::ios::binary) << assembly;
  std::vector<std::string> command = {LOONIE_CXX, file, runtimeLibrary(), "-o", output};
#if !defined(__APPLE__)
  command.push_back("-pthread");
#elif defined(__x86_64__)
  command.insert(command.end(), {"-arch", "x86_64"});  // on an arm64 Mac, for tests
#endif
#ifdef __APPLE__
  if (debugInfo) command.push_back("-g");  // elsewhere the linker keeps it without a word
#endif
#ifdef LOONIE_SANITIZED
  command.push_back("-fsanitize=address,undefined");
#endif
#ifdef LOONIE_COVERAGE
  command.push_back("-fprofile-instr-generate");
#endif
  if (int code = runProgram(command); code != 0) {
    throw std::runtime_error("the assembler or linker failed");
  }
}

int runProgram(const std::vector<std::string>& command) {
  std::vector<char*> arguments;
  for (const std::string& argument : command) {
    arguments.push_back(const_cast<char*>(argument.c_str()));
  }
  arguments.push_back(nullptr);
  SignalsForChild signals;
  pid_t child;
  int error = posix_spawnp(&child, arguments[0], nullptr, nullptr, arguments.data(), environ);
  if (error != 0) {
    throw std::runtime_error("cannot run " + command[0] + ": " + std::strerror(error));
  }
  signals.setChild(child);
  int status = 0;
  while (waitpid(child, &status, 0) < 0 && errno == EINTR) {
  }
  return WIFSIGNALED(status) ? 128 + WTERMSIG(status) : WEXITSTATUS(status);
}

TemporaryDirectory::TemporaryDirectory() {
  std::string name = fs::temp_directory_path() / "loonie-XXXXXX";
  if (!mkdtemp(name.data())) throw std::runtime_error("cannot create a temporary directory");
  path_ = name;
}

TemporaryDirectory::~TemporaryDirectory() {
  std::error_code ignored;
  fs::remove_all(path_, ignored);
}

}  // namespace loonie::native
