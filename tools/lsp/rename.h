// Whether a name can be changed without changing what the program does.
#pragma once

#include <string>
#include <vector>

#include "lsp/analysis.h"

namespace loonie::lsp {

// Tries it out: writes `name` at all `places` of the source, which are in order, and compares
// what every name stands for before and after. Returns what is wrong, or "".
std::string problemWithRename(const Source& source, const Workspace& workspace,
                              const Analysis& before, const std::vector<Loc>& places,
                              const std::string& name);

}  // namespace loonie::lsp
