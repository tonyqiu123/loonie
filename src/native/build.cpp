#include "native/build.h"

#include <iostream>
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

CompiledModule compileToIr(std::shared_ptr<const Source> source, const BuildOptions& options) {
  Options frontEnd;
  frontEnd.foldConstants = options.foldConstants;
  frontEnd.removeDeadCode = options.removeDeadCode;
  CompiledModule out;
  out.session = std::make_unique<Session>(frontEnd, std::cout);
  // Added to the session, so that its places differ from those of the prelude.
  const Source& program = out.session->add(source->name, source->text);
  out.module = ir::lower(out.session->analyze(program), source);
  opt::run(*out.module, options.passes);
  return out;
}

Listing compileToAssembly(std::shared_ptr<const Source> source, const BuildOptions& options,
                          const Target& target) {
  CompiledModule compiled = compileToIr(std::move(source), options);
  return generate(*compiled.module, options.fewRegisters ? target.withFewRegisters() : target);
}

}  // namespace loonie::native
