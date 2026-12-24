#include "native/build.h"

#include <iostream>
#include <stdexcept>

#include "ir/lower.h"
#include "session.h"

namespace loonie::native {

const Target& hostTarget() {
#if defined(__x86_64__)
  throw std::runtime_error("the native back end has no code generator for x86-64 yet");
#elif defined(__APPLE__)
  return arm64(Target::System::MacOS);
#else
  return arm64(Target::System::Linux);
#endif
}

std::unique_ptr<ir::Module> compileToIr(std::shared_ptr<const Source> source,
                                        const BuildOptions& options) {
  Options frontEnd;
  frontEnd.foldConstants = options.foldConstants;
  frontEnd.removeDeadCode = options.removeDeadCode;
  Session session(frontEnd, std::cout);
  Block tree = session.analyze(*source);
  std::unique_ptr<ir::Module> module = ir::lower(tree, source);
  opt::run(*module, options.passes);
  return module;
}

Listing compileToAssembly(std::shared_ptr<const Source> source, const BuildOptions& options,
                          const Target& target) {
  std::unique_ptr<ir::Module> module = compileToIr(std::move(source), options);
  return generate(*module, options.fewRegisters ? target.withFewRegisters() : target);
}

}  // namespace loonie::native
