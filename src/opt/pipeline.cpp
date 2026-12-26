#include "opt/pipeline.h"

#include <format>
#include <stdexcept>

#include "opt/cfg.h"
#include "opt/checks.h"
#include "opt/counts.h"
#include "opt/dce.h"
#include "opt/early_work.h"
#include "opt/equality.h"
#include "opt/gvn.h"
#include "opt/inline.h"
#include "opt/last_round.h"
#include "opt/lengths.h"
#include "opt/licm.h"
#include "opt/mem2reg.h"
#include "opt/pairs.h"
#include "opt/recursion.h"
#include "opt/room.h"
#include "opt/rotation.h"
#include "opt/scalars.h"
#include "opt/sccp.h"
#include "opt/selects.h"
#include "opt/strength.h"
#include "opt/strings.h"
#include "opt/threading.h"
#include "opt/vectors.h"

namespace loonie::opt {
namespace {

// A pass over one function at a time, or over the whole module.
struct Pass {
  std::string name;
  void (*run)(ir::Function&) = nullptr;
  void (*runOnModule)(ir::Module&) = nullptr;
  void (*runWithOptions)(ir::Function&, const PassOptions&) = nullptr;
};

// A pass can appear more than once: one pass often makes work for another.
const std::vector<Pass> kPipeline = {
    // Make functions small, so that more of them can be inlined.
    {"simplify-cfg", simplifyCfg},
    {"gvn", numberValues},
    {"sccp", propagateConstants},
    {"simplify-cfg", simplifyCfg},
    {"dce", removeDeadInstructions},
    {"loop-recursion", loopRecursion},
    {"inline", nullptr, inlineCalls},
    // Now the real work.
    {"simplify-cfg", simplifyCfg},
    {"gvn", numberValues},
    {"sccp", propagateConstants},
    {"simplify-cfg", simplifyCfg},
    {"loop-rotation", rotateLoops},
    {"scalar-replacement", replaceObjects},
    // Which variant an enum is may be a constant now, or depend on the way taken only.
    {"sccp", propagateConstants},
    {"simplify-cfg", simplifyCfg},
    // Leaves tests that the next pass skips, so that a text of the wrong length costs one.
    {"string-equality", compareInPlace},
    {"jump-threading", threadJumps},
    {"simplify-cfg", simplifyCfg},
    {"string-building", buildStrings},
    {"licm", hoistInvariants},
    {"gvn", numberValues},
    // Loops have a block in front of them now, where the prover finds their entry test.
    {"check-elimination", removeChecks},
    {"array-lengths", keepLengths},
    {"array-room", expectPushes},
    {"strength-reduction", reduceStrength},
    // Without the checks, more is known to run in every round.
    {"licm", hoistInvariants},
    {"gvn", numberValues},
    {"dce", removeDeadInstructions},
    // Late, because a branch tells the passes above more than a select does.
    {"if-conversion", convertBranches},
    {"simplify-cfg", simplifyCfg},
    // Last, so that no other pass has to know about pairs, or about sixteen bytes at once.
    {.name = "vector-loops", .runWithOptions = vectorizeLoops},
    {"count-bytes", countBytes},
    // Behind the loops that do many rounds at once: those cannot wait for the last round.
    {"last-round", reuseLastRound},
    {"float-pairs", pairFloats},
    {"dce", removeDeadInstructions},
    // Only the order changes from here on.
    {.name = "early-work", .runWithOptions = workBeforeDivisions},
};

}  // namespace

const std::set<std::string>& passNames() {
  static const auto names = [] {
    std::set<std::string> out;
    for (const Pass& pass : kPipeline) out.insert(pass.name);
    return out;
  }();
  return names;
}

void run(ir::Module& module, const PassOptions& options) {
  auto finished = [&](std::string_view pass) {
    if (options.observer) options.observer(pass, module);
    if (!options.verify) return;
    if (std::string problem = ir::verify(module); !problem.empty()) {
      throw std::logic_error(std::format("broken IR after {}: {}", pass, problem));
    }
  };
  auto run = [&](const Pass& pass) {
    if (pass.runOnModule) pass.runOnModule(module);
    for (auto& function : module.functions) {
      if (pass.run) pass.run(*function);
      if (pass.runWithOptions) pass.runWithOptions(*function, options);
    }
    finished(pass.name);
  };

  finished("lower");
  // Not optional: the back end needs SSA form.
  run({"mem2reg", options.keepVariables ? promoteAndKeepLocals : promoteLocals});
  for (const Pass& pass : kPipeline) {
    if (options.optimize && !options.disabled.contains(pass.name)) run(pass);
  }
  if (options.optimize) findUnusedFunctions(module);
  run({"bypass-checks", bypassChecks});
}

}  // namespace loonie::opt
