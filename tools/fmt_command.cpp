#include "fmt_command.h"

#include <fstream>
#include <iostream>
#include <iterator>

#include "commands.h"
#include "diagnostics.h"
#include "format.h"

namespace loonie {
namespace {

constexpr const char* kUsage = R"(usage: loonie fmt [--check] PATH...

Formats every .loonie file under the given files and folders. With - as the only
path, reads a program from stdin and writes it to stdout.

  --check   change nothing, list the files that are not formatted, and exit with 1
            if there are any
)";

enum class Outcome { Clean, Changed, Failed };

Outcome formatFile(const std::string& path, bool check) {
  Source source;
  if (!readSource(path, source)) return Outcome::Failed;
  try {
    std::string result = format(source);
    if (result == source.text) return Outcome::Clean;
    if (!check) std::ofstream(path, std::ios::binary) << result;
    std::cout << path << "\n";
    return Outcome::Changed;
  } catch (const CompileError& error) {
    std::cerr << format(error, source);
    return Outcome::Failed;
  }
}

int formatStdin() {
  Source source{"stdin", {std::istreambuf_iterator<char>(std::cin), {}}};
  try {
    std::cout << format(source);
    return 0;
  } catch (const CompileError& error) {
    std::cerr << format(error, source);
    return 65;
  }
}

}  // namespace

int fmtCommand(const std::vector<std::string>& args) {
  bool check = false;
  std::vector<std::string> paths;
  for (const std::string& arg : args) {
    if (arg == "--check") {
      check = true;
    } else {
      paths.push_back(arg);
    }
  }
  if (paths.empty() || (paths[0].starts_with("-") && paths[0] != "-")) {
    std::cerr << kUsage;
    return 64;
  }
  if (paths[0] == "-") return formatStdin();

  bool changed = false;
  bool failed = false;
  for (const std::string& file : findPrograms(paths)) {
    Outcome outcome = formatFile(file, check);
    changed |= outcome == Outcome::Changed;
    failed |= outcome == Outcome::Failed;
  }
  if (failed) return 65;
  return check && changed ? 1 : 0;
}

}  // namespace loonie
