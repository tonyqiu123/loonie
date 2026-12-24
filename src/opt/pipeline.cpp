#include "opt/pipeline.h"

#include <format>
#include <stdexcept>

#include "opt/mem2reg.h"

namespace loonie::opt {

void run(ir::Module& module, const PassOptions& options) {
  auto finished = [&](std::string_view pass) {
    if (options.observer) options.observer(pass, module);
    if (!options.verify) return;
    if (std::string problem = ir::verify(module); !problem.empty()) {
      throw std::logic_error(std::format("broken IR after {}: {}", pass, problem));
    }
  };
  auto eachFunction = [&](std::string_view pass, void (*body)(ir::Function&)) {
    for (auto& function : module.functions) body(*function);
    finished(pass);
  };

  finished("lower");
  eachFunction("mem2reg", promoteLocals);
}

}  // namespace loonie::opt
