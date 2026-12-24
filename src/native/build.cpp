#include "native/build.h"

#include <stdexcept>

#include "ir/lower.h"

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
  std::unique_ptr<ir::Module> module = ir::lower(tree, session.program().sources, source.file);
  opt::run(*module, options.passes);
  return module;
}

Listing compileToAssembly(Session& session, const Source& source, const BuildOptions& options,
                          const Target& target) {
  std::unique_ptr<ir::Module> module = compileToIr(session, source, options);
  return generate(*module, options.fewRegisters ? target.withFewRegisters() : target);
}

}  // namespace loonie::native
