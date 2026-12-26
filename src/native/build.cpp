#include "native/build.h"

#include <algorithm>
#include <filesystem>
#include <stdexcept>

#include "ir/lower.h"
#include "native/debug.h"

namespace loonie::native {

const Target& hostTarget() {
#if defined(__APPLE__)
  constexpr auto kSystem = Target::System::MacOS;
#else
  constexpr auto kSystem = Target::System::Linux;
#endif
#if defined(__x86_64__)
  return x64(kSystem);
#else
  return arm64(kSystem);
#endif
}

std::unique_ptr<ir::Module> compileToIr(Session& session, const Source& source,
                                        const BuildOptions& options) {
  Block tree = session.analyze(source);
  opt::PassOptions passes = options.passes;
  // The optimizer would have to keep track of them.
  passes.keepVariables = options.debugInfo && !passes.optimize;
  std::unique_ptr<ir::Module> module =
      ir::lower(tree, session.program().sources, source.file, passes.keepVariables);
  opt::run(*module, passes);
  return module;
}

Listing compileToAssembly(Session& session, const Source& source, const BuildOptions& options,
                          const Target& target) {
  const Target used = options.fewRegisters ? target.withFewRegisters() : target;
  BuildOptions forTarget = options;
  forTarget.passes.comparesPairsOfInts = used.comparesPairsOfInts;
  forTarget.passes.gainsFromEarlyWork = used.gainsFromEarlyWork;
  forTarget.passes.pairRegisters = static_cast<int>(
      std::ranges::count_if(used.allocatable, [](Reg reg) { return reg >= kFirstFloat; }));
  std::unique_ptr<ir::Module> module = compileToIr(session, source, forTarget);
  Listing listing = generate(*module, used);
  if (options.debugInfo) {
    addDebugInfo(listing, *module, used, std::filesystem::current_path().string());
  }
  return listing;
}

}  // namespace loonie::native
