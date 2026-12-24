// Command line entry point: run a file, dump a stage, or start the REPL.
#include <cstdlib>
#include <format>
#include <iostream>
#include <optional>
#include <utility>

#include "bytecode_file.h"
#include "commands.h"
#include "native/build.h"
#include "native/toolchain.h"
#include "session.h"
#include "syntax/dump.h"
#include "syntax/lexer.h"
#include "syntax/parser.h"

namespace {

using namespace loonie;

// Exit codes from sysexits.h, so scripts can tell the failures apart.
enum ExitCode {
  kOk = 0, kUsageError = 64, kCompileError = 65, kNoInput = 66, kRuntimeError = 70, kInternalError = 71
};

constexpr const char* kUsage = R"(usage: loonie [options] [file.loonie [arguments]]
       loonie build [options] file.loonie -o program
       loonie COMMAND [arguments]

Without a file, starts a REPL. `build` compiles to a program for this machine.

  --dump-syntax     print the syntax tree, with the places in the source, do not run
  --dump-ast        print the checked and optimized tree, do not run
  --dump-bytecode   print the bytecode, do not run
  --save-bytecode   print the compiled program in a form that --run-bytecode reads
  --run-bytecode    run a file that --save-bytecode made, and only one you trust
  --native          compile to machine code and run that
  --dump-ir         print the IR of the native back end after each pass, do not run
  --dump-asm        print the assembly, do not run
  -g                build with debug information, for debuggers and profilers. Variables
                    are in it with --no-opt only
  --no-pass NAME    turn off one pass of the native optimizer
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

void report(const CompileError& error, const Session& session) {
  std::cout.flush();
  std::cerr << format(error, session.program().sources);
}

void report(const RuntimeError& error) {
  std::cout.flush();
  std::cerr << error.format();
}

// True while there are more opening than closing brackets. After an error there is
// nothing to wait for: the full compile reports it.
bool isIncomplete(const std::string& text) {
  int open = 0;
  Source source{"repl", text};
  Diagnostics diagnostics;
  for (const Token& token : tokenize(source, diagnostics)) {
    if (token.kind == Tok::LeftBrace || token.kind == Tok::LeftParen ||
        token.kind == Tok::LeftBracket) {
      ++open;
    }
    if (token.kind == Tok::RightBrace || token.kind == Tok::RightParen ||
        token.kind == Tok::RightBracket) {
      --open;
    }
  }
  return open > 0 && diagnostics.empty();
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
    const Source& source = session.add("repl", std::exchange(text, ""));
    try {
      session.run(source);
    } catch (const CompileError& error) {
      report(error, session);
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

int runNative(Session& session, const Source& source, NativeJob job, const Options& options) {
  if (job.dumpIr) {
    job.options.passes.observer = [](std::string_view pass, const ir::Module& module) {
      std::cout << "; after " << pass << "\n" << ir::dump(module) << "\n";
    };
    native::compileToIr(session, source, job.options);
    return kOk;
  }
  std::string assembly =
      native::compileToAssembly(session, source, job.options, native::hostTarget()).text();
  if (job.dumpAssembly) {
    std::cout << assembly;
    return kOk;
  }
  if (!job.output.empty()) {
    native::assembleAndLink(assembly, job.output, job.options.debugInfo);
    return kOk;
  }
  native::TemporaryDirectory directory;
  std::string program = directory.path() / "program";
  native::assembleAndLink(assembly, program);
  // Compiled programs take no options of their own, so these travel as variables.
  if (options.heap.stress) setenv("LOONIE_GC_STRESS", "1", 1);
  setenv("LOONIE_MAX_HEAP", std::to_string(options.heap.maxBytes >> 20).c_str(), 1);
  std::vector<std::string> command = {program};
  command.insert(command.end(), options.arguments.begin(), options.arguments.end());
  return native::runProgram(command);
}

int start(int argc, char** argv) {
  if (argc > 1) {
    if (const Command* command = findCommand(argv[1])) return command->run({argv + 2, argv + argc});
  }
  Options options;
  bool showSyntax = false;
  bool showTree = false;
  bool showBytecode = false;
  bool saveBytecode = false;
  bool runBytecode = false;
  bool gcStats = false;
  NativeJob job;
  bool build = argc > 1 && std::string_view(argv[1]) == "build";
  bool useNative = build;
  std::string path;

  for (int i = build ? 2 : 1; i < argc; ++i) {
    std::string arg = argv[i];
    if (arg == "--dump-syntax") {
      showSyntax = true;
    } else if (arg == "--dump-ast") {
      showTree = true;
    } else if (arg == "--dump-bytecode") {
      showBytecode = true;
    } else if (arg == "--save-bytecode") {
      saveBytecode = true;
    } else if (arg == "--run-bytecode") {
      runBytecode = true;
    } else if (arg == "--native") {
      useNative = true;
    } else if (arg == "--dump-ir") {
      useNative = job.dumpIr = true;
    } else if (arg == "--dump-asm") {
      useNative = job.dumpAssembly = true;
    } else if (arg == "-g") {
      job.options.debugInfo = true;
    } else if (arg == "--few-registers") {
      job.options.fewRegisters = true;
    } else if (arg == "--verify-ir") {
      job.options.passes.verify = true;
    } else if (arg == "-o" && build && i + 1 < argc) {
      job.output = argv[++i];
    } else if (arg == "--no-opt") {
      options.foldConstants = options.removeDeadCode = options.peephole = false;
      job.options.passes.optimize = false;
    } else if (arg == "--no-pass" && i + 1 < argc && opt::passNames().contains(argv[i + 1])) {
      job.options.passes.disabled.insert(argv[++i]);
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
      std::optional<size_t> limit = Heap::parseLimit(argv[++i]);
      if (!limit) {
        std::cerr << "--max-heap needs a number of MB, and this is none: " << argv[i] << "\n";
        return kUsageError;
      }
      options.heap.maxBytes = *limit;
    } else if (arg == "--help") {
      std::cout << kUsage << "\nCommands:\n" << describeCommands();
      return kOk;
    } else if (!arg.starts_with("-") && path.empty()) {
      path = arg;
      if (!build) options.arguments = {argv + i + 1, argv + argc};
      if (!build) break;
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

  std::optional<Source> file = readSource(path);
  if (!file) return kNoInput;

  Heap::Stats stats;
  Session session(options, std::cout);
  const Source& source = session.add(file->name, file->text, file->directory);
  try {
    if (useNative) return runNative(session, source, job, options);
    if (showSyntax) {
      Diagnostics diagnostics;
      std::cout << syntax::dump(parse(tokenize(source, diagnostics), diagnostics));
      diagnostics.throwIfAny();
    } else if (showTree) {
      std::cout << dumpTree(session.analyze(source));
    } else if (showBytecode) {
      session.compile(source);
      for (const auto& function : session.program().functions) {
        std::cout << disassemble(*function, session.program()) << "\n";
      }
    } else if (saveBytecode) {
      std::cout << writeBytecode(session.program(), *session.compile(source));
    } else if (runBytecode) {
      LoadedProgram loaded = readBytecode(source.text);
      VM vm(loaded.program, std::cout, options.heap, options.arguments);
      vm.run(*loaded.script);
      stats = vm.heapStats();
    } else {
      session.run(source);
      stats = session.heapStats();
    }
  } catch (const CompileError& error) {
    report(error, session);
    return kCompileError;
  } catch (const BadBytecode& error) {
    std::cerr << "error: " << error.what() << "\n";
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
    std::cerr << std::format("gc: {} collections, {} objects freed, {} bytes in use, {} at peak\n",
                             stats.collections, stats.objectsFreed, stats.bytes, stats.peakBytes);
  }
  return kOk;
}

}  // namespace

int main(int argc, char** argv) {
  std::ios::sync_with_stdio(false);
  try {
    return start(argc, argv);
  } catch (const ProgramExit& exit) {
    std::cout.flush();
    return exit.code;
  }
}
