#include "native/build.h"

#include <iostream>
#include <stdexcept>

#include "ir/lower.h"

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

CompiledModule compileToIr(std::shared_ptr<const Source> source, const BuildOptions& options) {
  Options frontEnd;
  frontEnd.foldConstants = options.foldConstants;
  frontEnd.removeDeadCode = options.removeDeadCode;
  CompiledModule out;
  out.session = std::make_unique<Session>(frontEnd, std::cout);
  out.module = ir::lower(out.session->analyze(*source), source);
  opt::run(*out.module, options.passes);
  return out;
}

Listing compileToAssembly(std::shared_ptr<const Source> source, const BuildOptions& options,
                          const Target& target) {
  CompiledModule compiled = compileToIr(std::move(source), options);
  return generate(*compiled.module, options.fewRegisters ? target.withFewRegisters() : target);
}

}  // namespace loonie::native
