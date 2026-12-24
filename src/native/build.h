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
  bool fewRegisters = false;  // for tests: makes the register allocator work hard
  bool debugInfo = false;
  opt::PassOptions passes;
};

// The processor and system that this compiler was built for.
const Target& hostTarget();

// Everything up to optimized IR. The session has the source, and it owns the types that
// the module points to. Throws CompileError.
std::unique_ptr<ir::Module> compileToIr(Session& session, const Source& source,
                                        const BuildOptions& options);

// Everything up to assembly. Works for any target on any machine.
Listing compileToAssembly(Session& session, const Source& source, const BuildOptions& options,
                          const Target& target);

}  // namespace loonie::native
