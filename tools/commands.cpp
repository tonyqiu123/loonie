#include "commands.h"

#include <algorithm>
#include <filesystem>
#include <format>
#include <fstream>
#include <iostream>
#include <iterator>

#include "explain.h"
#include "fmt_command.h"
#include "lsp/lsp_command.h"
#include "test_command.h"

namespace loonie {
namespace {

int explainCommand(const std::vector<std::string>& args) {
  if (args.size() != 1 || args[0].starts_with("--")) {
    std::cerr << "usage: loonie explain FILE\n";
    return 64;
  }
  std::optional<Source> source = readSource(args[0]);
  if (!source) return 66;
  std::cout << explain(*source).dump() << "\n";
  return 0;
}

int versionCommand(const std::vector<std::string>&) {
  std::cout << "loonie " LOONIE_VERSION "\n";
  return 0;
}

constexpr Command kCommands[] = {
    {"fmt", "[--check] PATH...", "rewrite programs in the standard style", fmtCommand},
    {"test", "PATH...", "run the test functions in _test.loonie files", testCommand},
    {"lsp", "", "the language server for editors, over stdin and stdout", lspCommand},
    {"explain", "FILE", "print what every stage makes of a program, as JSON", explainCommand},
    {"--version", "", "print the version", versionCommand},
};

}  // namespace

const Command* findCommand(std::string_view name) {
  for (const Command& command : kCommands) {
    if (command.name == name) return &command;
  }
  return nullptr;
}

std::string describeCommands() {
  std::string out;
  for (const Command& command : kCommands) {
    out += std::format("  {:<24}{}\n", std::format("{} {}", command.name, command.arguments),
                       command.summary);
  }
  return out;
}

std::optional<Source> readSource(const std::string& path) {
  std::ifstream file(path, std::ios::binary);
  if (!file) {
    std::cerr << "cannot open " << path << "\n";
    return {};
  }
  size_t name = path.find_last_of('/') + 1;
  Source source{path.substr(name), {std::istreambuf_iterator<char>(file), {}}};
  source.directory = path.substr(0, name);
  return source;
}

std::string format(const CompileError& error, const Source& source) {
  Sources sources;
  sources.add(source.name, source.text);
  return format(error, sources);
}

std::vector<std::string> findPrograms(const std::vector<std::string>& paths) {
  std::vector<std::string> found;
  for (const std::string& path : paths) {
    if (!std::filesystem::is_directory(path)) {
      found.push_back(path);
      continue;
    }
    for (const auto& entry : std::filesystem::recursive_directory_iterator(path)) {
      if (entry.path().extension() == ".loonie") found.push_back(entry.path().string());
    }
  }
  std::ranges::sort(found);
  return found;
}

}  // namespace loonie
