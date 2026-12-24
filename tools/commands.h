// The subcommands, such as `loonie explain`. Each one is a function in its own
// file; the table in commands.cpp is the only place that lists them.
#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "diagnostics.h"
#include "source.h"

namespace loonie {

struct Command {
  std::string_view name;
  std::string_view arguments;
  std::string_view summary;
  // Gets the arguments after the name and returns the exit code.
  int (*run)(const std::vector<std::string>& args);
};

// Null when there is no such command; the argument is then a file to run.
const Command* findCommand(std::string_view name);
// One line per command, for --help.
std::string describeCommands();

// Reads a whole file. Returns nothing and prints a message when that fails.
std::optional<Source> readSource(const std::string& path);

// The errors of a program that is just this file.
std::string format(const CompileError& error, const Source& source);

// The given files, and every .loonie file in the given folders, sorted.
std::vector<std::string> findPrograms(const std::vector<std::string>& paths);

}  // namespace loonie
