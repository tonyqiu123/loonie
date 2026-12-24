// Command line entry point: run a file, dump a stage, or start the REPL.
#include <cstdlib>
#include <format>
#include <fstream>
#include <iostream>
#include <iterator>

#include "lexer.h"
#include "session.h"

namespace {

using namespace loonie;

// Exit codes from sysexits.h, so scripts can tell the failures apart.
enum ExitCode { kOk = 0, kUsageError = 64, kCompileError = 65, kNoInput = 66, kRuntimeError = 70 };

constexpr const char* kUsage = R"(usage: loonie [options] [file.loonie]

Without a file, starts a REPL.

  --dump-ast        print the checked and optimized syntax tree, do not run
  --dump-bytecode   print the bytecode, do not run
  --no-opt          turn off all three optimization passes
  --no-fold         turn off constant folding
  --no-dce          turn off dead code removal
  --no-peephole     turn off the peephole pass
  --gc-stress       collect garbage before every allocation
  --max-heap MB     stop with an error above this heap size (default 1024)
  --gc-stats        print garbage collector totals to stderr at the end
  --help            show this text
)";

void report(const CompileError& error, const Source& source) {
  std::cout.flush();
  std::cerr << formatError("error", error.what(), source, error.loc, error.help);
}

void report(const RuntimeError& error) {
  std::cout.flush();
  std::cerr << error.format();
}

// True while there are more opening than closing brackets, or a string literal
// problem that only the full compile should report.
bool isIncomplete(const std::string& text) {
  int open = 0;
  try {
    Source source{"repl", text};
    for (const Token& token : tokenize(source)) {
      if (token.kind == Tok::LeftBrace || token.kind == Tok::LeftParen ||
          token.kind == Tok::LeftBracket) {
        ++open;
      }
      if (token.kind == Tok::RightBrace || token.kind == Tok::RightParen ||
          token.kind == Tok::RightBracket) {
        --open;
      }
    }
  } catch (const CompileError&) {
    return false;
  }
  return open > 0;
}

int repl(Options options) {
  options.repl = true;
  Session session(options, std::cout);
  std::cout << "loonie REPL. Ctrl-D leaves.\n";
  std::string text;
  std::string line;
  while (std::cout << (text.empty() ? "> " : "| ") << std::flush, std::getline(std::cin, line)) {
    text += line + "\n";
    if (isIncomplete(text)) continue;
    auto source = std::make_shared<const Source>(Source{"repl", std::move(text)});
    text.clear();
    try {
      session.run(source);
    } catch (const CompileError& error) {
      report(error, *source);
    } catch (const RuntimeError& error) {
      report(error);
    }
  }
  std::cout << "\n";
  return kOk;
}

}  // namespace

int main(int argc, char** argv) {
  std::ios::sync_with_stdio(false);
  Options options;
  bool dumpTree = false;
  bool dumpBytecode = false;
  bool gcStats = false;
  std::string path;

  for (int i = 1; i < argc; ++i) {
    std::string arg = argv[i];
    if (arg == "--dump-ast") {
      dumpTree = true;
    } else if (arg == "--dump-bytecode") {
      dumpBytecode = true;
    } else if (arg == "--no-opt") {
      options.foldConstants = options.removeDeadCode = options.peephole = false;
    } else if (arg == "--no-fold") {
      options.foldConstants = false;
    } else if (arg == "--no-dce") {
      options.removeDeadCode = false;
    } else if (arg == "--no-peephole") {
      options.peephole = false;
    } else if (arg == "--gc-stress") {
      options.heap.stress = true;
    } else if (arg == "--gc-stats") {
      gcStats = true;
    } else if (arg == "--max-heap" && i + 1 < argc) {
      options.heap.maxBytes = std::strtoull(argv[++i], nullptr, 10) << 20;
    } else if (arg == "--help") {
      std::cout << kUsage;
      return kOk;
    } else if (!arg.starts_with("-") && path.empty()) {
      path = arg;
    } else {
      std::cerr << "unexpected argument: " << arg << "\n\n" << kUsage;
      return kUsageError;
    }
  }
  if (path.empty()) return repl(options);

  std::ifstream file(path, std::ios::binary);
  if (!file) {
    std::cerr << "cannot open " << path << "\n";
    return kNoInput;
  }
  std::string text{std::istreambuf_iterator<char>(file), {}};
  auto source = std::make_shared<const Source>(
      Source{path.substr(path.find_last_of('/') + 1), std::move(text)});

  Session session(options, std::cout);
  try {
    if (dumpTree) {
      std::cout << dumpAst(session.analyze(*source));
    } else if (dumpBytecode) {
      session.compile(source);
      for (const auto& function : session.program().functions) {
        std::cout << disassemble(*function, session.program()) << "\n";
      }
    } else {
      session.run(source);
    }
  } catch (const CompileError& error) {
    report(error, *source);
    return kCompileError;
  } catch (const RuntimeError& error) {
    report(error);
    return kRuntimeError;
  }
  std::cout.flush();
  if (gcStats) {
    const auto& stats = session.heapStats();
    std::cerr << std::format("gc: {} collections, {} objects freed, {} bytes in use, {} at peak\n",
                             stats.collections, stats.objectsFreed, stats.bytes, stats.peakBytes);
  }
  return kOk;
}
