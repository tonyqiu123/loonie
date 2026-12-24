#include "commands.h"

#include <format>
#include <fstream>
#include <iostream>
#include <iterator>

#include "explain.h"

namespace loonie {
namespace {

int explainCommand(const std::vector<std::string>& args) {
  if (args.size() != 1) {
    std::cerr << "usage: loonie explain FILE\n";
    return 64;
  }
  std::optional<Source> source = readSource(args[0]);
  if (!source) return 66;
  std::cout << explain(*source).dump() << "\n";
  return 0;
}

constexpr Command kCommands[] = {
    {"explain", "FILE", "print what every stage makes of a program, as JSON", explainCommand},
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
    out += std::format("  {:<18}{}\n", std::format("{} {}", command.name, command.arguments),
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

}  // namespace loonie
