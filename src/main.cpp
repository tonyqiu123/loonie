// Command line entry point: run a file, dump a stage, or start the REPL.
#include <cstdlib>
#include <format>
#include <fstream>
#include <iostream>
#include <iterator>

#include "lexer.h"
#include "native/build.h"
#include "native/toolchain.h"
#include "session.h"

namespace {

using namespace loonie;

// Exit codes from sysexits.h, so scripts can tell the failures apart.
enum ExitCode {
  kOk = 0, kUsageError = 64, kCompileError = 65, kNoInput = 66, kRuntimeError = 70, kInternalError = 71
};

constexpr const char* kUsage = R"(usage: loonie [options] [file.loonie]
       loonie build [options] file.loonie -o program

Without a file, starts a REPL. `build` compiles to a program for this machine.

  --dump-ast        print the checked and optimized syntax tree, do not run
  --dump-bytecode   print the bytecode, do not run
  --native          compile to machine code and run that
  --dump-ir         print the IR of the native back end after each pass, do not run
  --dump-asm        print the assembly, do not run
  --verify-ir       check the IR after each pass
  --few-registers   leave the register allocator only a few, to test it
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

// Compiles with the native back end. Prints a stage, writes a program, or runs it.
struct NativeJob {
  bool dumpIr = false;
  bool dumpAssembly = false;
  std::string output;  // empty: run the program and throw it away
  native::BuildOptions options;
};

int runNative(std::shared_ptr<const Source> source, NativeJob job, const Options& options) {
  if (job.dumpIr) {
    job.options.passes.observer = [](std::string_view pass, const ir::Module& module) {
      std::cout << "; after " << pass << "\n" << ir::dump(module) << "\n";
    };
    native::compileToIr(std::move(source), job.options);
    return kOk;
  }
  std::string assembly =
      native::compileToAssembly(std::move(source), job.options, native::hostTarget()).text();
  if (job.dumpAssembly) {
    std::cout << assembly;
    return kOk;
  }
  if (!job.output.empty()) {
    native::assembleAndLink(assembly, job.output);
    return kOk;
  }
  native::TemporaryDirectory directory;
  std::string program = directory.path() / "program";
  native::assembleAndLink(assembly, program);
  // Compiled programs take no options of their own, so these travel as variables.
  if (options.heap.stress) setenv("LOONIE_GC_STRESS", "1", 1);
  setenv("LOONIE_MAX_HEAP", std::to_string(options.heap.maxBytes >> 20).c_str(), 1);
  return native::runProgram({program});
}

}  // namespace

int main(int argc, char** argv) {
  std::ios::sync_with_stdio(false);
  Options options;
  bool dumpTree = false;
  bool dumpBytecode = false;
  bool gcStats = false;
  NativeJob job;
  bool build = argc > 1 && std::string_view(argv[1]) == "build";
  bool useNative = build;
  std::string path;

  for (int i = build ? 2 : 1; i < argc; ++i) {
    std::string arg = argv[i];
    if (arg == "--dump-ast") {
      dumpTree = true;
    } else if (arg == "--dump-bytecode") {
      dumpBytecode = true;
    } else if (arg == "--native") {
      useNative = true;
    } else if (arg == "--dump-ir") {
      useNative = job.dumpIr = true;
    } else if (arg == "--dump-asm") {
      useNative = job.dumpAssembly = true;
    } else if (arg == "--few-registers") {
      job.options.fewRegisters = true;
    } else if (arg == "--verify-ir") {
      job.options.passes.verify = true;
    } else if (arg == "-o" && build && i + 1 < argc) {
      job.output = argv[++i];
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
  if (build && (path.empty() || job.output.empty())) {
    std::cerr << "build needs a file and -o\n\n" << kUsage;
    return kUsageError;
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
    if (useNative) {
      job.options.foldConstants = options.foldConstants;
      job.options.removeDeadCode = options.removeDeadCode;
      return runNative(source, job, options);
    }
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
  } catch (const std::exception& error) {
    std::cerr << "error: " << error.what() << "\n";
    return kInternalError;
  }
  std::cout.flush();
  if (gcStats) {
    const auto& stats = session.heapStats();
    std::cerr << std::format("gc: {} collections, {} objects freed, {} bytes in use, {} at peak\n",
                             stats.collections, stats.objectsFreed, stats.bytes, stats.peakBytes);
  }
  return kOk;
}
