// `loonie build` and `loonie --native`: from source text to a program on disk.
#pragma once

#include <memory>
#include <string>
#include <vector>

#include "native/emit.h"
#include "opt/pipeline.h"
#include "session.h"
#include "source.h"

namespace loonie::native {

struct BuildOptions {
  bool foldConstants = true;
  bool removeDeadCode = true;
  bool fewRegisters = false;  // for tests: makes the register allocator work hard
  opt::PassOptions passes;
};

// The processor and system that this compiler was built for.
const Target& hostTarget();

struct CompiledModule {
  std::unique_ptr<Session> session;  // owns the types that the module points to
  std::unique_ptr<ir::Module> module;
};

// Everything up to optimized IR. Throws CompileError.
CompiledModule compileToIr(std::shared_ptr<const Source> source,
                           const BuildOptions& options);

// Everything up to assembly. Works for any target on any machine.
Listing compileToAssembly(std::shared_ptr<const Source> source, const BuildOptions& options,
                          const Target& target);

}  // namespace loonie::native
