#include "test_command.h"

#include <algorithm>
#include <chrono>
#include <format>
#include <iostream>
#include <sstream>

#include "commands.h"
#include "library.h"
#include "session.h"
#include "syntax/lexer.h"
#include "syntax/parser.h"

namespace loonie {
namespace {

constexpr const char* kUsage = R"(usage: loonie test [--filter TEXT] PATH...

Runs every top-level function without parameters whose name starts with "test". Each
one gets a fresh start: the statements outside of functions run again before it. A
test fails when it stops with a run-time error, such as a failed assert. In folders,
only the files that end in _test.loonie count.

  --filter TEXT   only run tests with TEXT in their name
)";

struct Totals {
  int passed = 0;
  int failed = 0;
};

// The program must have no errors.
std::vector<std::string> testsIn(const Source& source) {
  Diagnostics diagnostics;
  std::vector<std::string> names;
  for (const syntax::StmtPtr& stmt : parse(tokenize(source, diagnostics), diagnostics)) {
    const auto* fn = std::get_if<syntax::FnStmt>(&stmt->node);
    if (!fn || !fn->function->params.empty()) continue;
    if (fn->function->name.text.starts_with("test")) names.push_back(fn->function->name.text);
  }
  return names;
}

// The errors that keep the whole file from running, or "".
std::string errorsIn(const Source& source) {
  Session session({}, std::cout);
  try {
    session.compile(session.add(source.name, source.text, source.directory));
    return "";
  } catch (const CompileError& error) {
    return format(error, session.program().sources);
  }
}

std::string indented(const std::string& text) {
  std::istringstream lines(text);
  std::string out;
  for (std::string line; std::getline(lines, line);) {
    out += line.empty() ? "\n" : "    " + line + "\n";
  }
  return out;
}

// The test is an ordinary program with one more line at the end, so it goes through
// the same stages as every program.
bool runTest(const Source& source, const std::string& name) {
  std::string program = source.text;
  if (!program.ends_with('\n')) program += '\n';
  auto addedLine = std::ranges::count(program, '\n') + 1;
  program += name + "();\n";

  std::ostringstream printed;
  std::string error;
  auto start = std::chrono::steady_clock::now();
  try {
    Session session({}, printed);
    session.run(session.add(source.name, std::move(program), source.directory));
  } catch (RuntimeError& e) {
    // Nobody can find the added line in the file.
    if (e.trace.back().loc.line == addedLine) e.trace.pop_back();
    error = e.format();
  } catch (const ProgramExit& exit) {
    error = std::format("the test ended the program with exit({})\n", exit.code);
  }
  std::chrono::duration<double, std::milli> time = std::chrono::steady_clock::now() - start;
  std::cout << std::format("  {:<7} {} ({:.1f} ms)\n", error.empty() ? "ok" : "FAILED", name,
                           time.count());
  // What a test prints only matters when it fails.
  if (!error.empty()) std::cout << indented(printed.str() + error);
  return error.empty();
}

void runFile(const std::string& path, const std::string& filter, Totals& totals) {
  std::optional<Source> source = readSource(path);
  if (!source) {
    ++totals.failed;
    return;
  }
  std::cout << path << "\n";
  if (std::string errors = errorsIn(*source); !errors.empty()) {
    std::cout << indented(errors);
    ++totals.failed;
    return;
  }
  for (const std::string& name : testsIn(*source)) {
    if (name.find(filter) == std::string::npos) continue;
    ++(runTest(*source, name) ? totals.passed : totals.failed);
  }
}

}  // namespace

int testCommand(const std::vector<std::string>& args) {
  std::string filter;
  std::vector<std::string> paths;
  for (size_t i = 0; i < args.size(); ++i) {
    if (args[i] == "--filter" && i + 1 < args.size()) {
      filter = args[++i];
    } else if (args[i].starts_with("-")) {
      paths.clear();
      break;
    } else {
      paths.push_back(args[i]);
    }
  }
  if (paths.empty()) {
    std::cerr << kUsage;
    return 64;
  }

  std::vector<std::string> files = findPrograms(paths);
  // A file that was named itself does not need the ending.
  std::erase_if(files, [&](const std::string& file) {
    return !file.ends_with("_test.loonie") && std::ranges::find(paths, file) == paths.end();
  });
  Totals totals;
  for (const std::string& file : files) runFile(file, filter, totals);
  std::cout << std::format("{} passed, {} failed\n", totals.passed, totals.failed);
  return totals.failed > 0 ? 1 : 0;
}

}  // namespace loonie
