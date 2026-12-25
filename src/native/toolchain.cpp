#include "native/toolchain.h"

#include <signal.h>
#include <spawn.h>
#include <stdlib.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cerrno>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <stdexcept>
#include <string_view>

#if defined(__APPLE__)
#include <mach-o/dyld.h>
#endif

extern char** environ;
#ifdef LOONIE_COVERAGE
extern "C" int __llvm_profile_write_file();
#endif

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

std::vector<char*> pointersTo(const std::vector<std::string>& command) {
  std::vector<char*> arguments;
  for (const std::string& argument : command) {
    arguments.push_back(const_cast<char*>(argument.c_str()));
  }
  arguments.push_back(nullptr);
  return arguments;
}

// Returns whether the program has ended without an error.
bool run(const std::vector<std::string>& command) {
  std::vector<char*> arguments = pointersTo(command);
  pid_t child;
  int error = posix_spawnp(&child, arguments[0], nullptr, nullptr, arguments.data(), environ);
  if (error != 0) {
    throw std::runtime_error("cannot run " + command[0] + ": " + std::strerror(error));
  }
  int status = 0;
  while (waitpid(child, &status, 0) < 0 && errno == EINTR) {
  }
  return WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

#if !defined(__APPLE__) && !defined(LOONIE_SANITIZED)
// Some systems have the C++ library only as a shared one.
bool hasStaticLibrary() {
  // Prints a path, or only the name if there is no such file.
  std::FILE* answer = popen("'" LOONIE_CXX "' -print-file-name=libstdc++.a", "r");
  if (!answer) return false;
  char text[4096] = "";
  size_t length = std::fread(text, 1, sizeof text - 1, answer);
  return pclose(answer) == 0 && std::string_view(text, length).find('/') != std::string_view::npos;
}
#endif

// Waits until no process has the other end of the pipe anymore, and then deletes the directory.
[[noreturn]] void deleteAfterwards(const fs::path& directory, int pipe) {
  setsid();  // what stops the others does not stop this one
  // Whoever reads the output of a program waits until nobody can write anymore.
  for (int file : {STDIN_FILENO, STDOUT_FILENO, STDERR_FILENO}) {
    if (file != pipe) close(file);
  }
  char byte;
  ssize_t count;
  do {
    count = read(pipe, &byte, 1);
  } while (count > 0 || (count < 0 && errno == EINTR));
  std::error_code ignored;
  fs::remove_all(directory, ignored);
  _exit(0);
}

}  // namespace

void assembleAndLink(const std::string& assembly, const fs::path& output,
                     [[maybe_unused]] bool debugInfo) {
  TemporaryDirectory directory;
  fs::path file = directory.path() / "program.s";
  std::ofstream(file, std::ios::binary) << assembly;
  std::vector<std::string> command = {LOONIE_CXX, file, runtimeLibrary(), "-o", output};
#if !defined(__APPLE__)
  command.push_back("-pthread");
#ifndef LOONIE_SANITIZED
  // To find and load the shared library takes longer than all the rest of a small program.
  if (hasStaticLibrary()) {
    command.insert(command.end(), {"-static-libstdc++", "-static-libgcc", "-Wl,--gc-sections"});
  }
#endif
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
  if (!run(command)) throw std::runtime_error("the assembler or linker failed");
}

void becomeProgram(const std::vector<std::string>& command) {
#ifdef LOONIE_COVERAGE
  __llvm_profile_write_file();  // this process never gets to its end
#endif
  std::vector<char*> arguments = pointersTo(command);
  execv(arguments[0], arguments.data());
  throw std::runtime_error("cannot run " + command[0] + ": " + std::strerror(errno));
}

TemporaryDirectory::TemporaryDirectory() {
  std::string name = fs::temp_directory_path() / "loonie-XXXXXX";
  if (!mkdtemp(name.data())) throw std::runtime_error("cannot create a temporary directory");
  path_ = name;
  int ends[2];
  if (pipe(ends) != 0) throw std::runtime_error("cannot create a pipe");
  helper_ = fork();
  if (helper_ < 0) throw std::runtime_error("cannot start a process");
  if (helper_ == 0) {
    close(ends[1]);
    deleteAfterwards(path_, ends[0]);
  }
  close(ends[0]);
  pipe_ = ends[1];
}

TemporaryDirectory::~TemporaryDirectory() {
  std::error_code ignored;
  fs::remove_all(path_, ignored);
  kill(helper_, SIGKILL);  // it has nothing left to do
  waitpid(helper_, nullptr, 0);
  close(pipe_);
}

}  // namespace loonie::native
