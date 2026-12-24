// What could be written at a place.
#pragma once

#include "json.h"
#include "lsp/workspace.h"

namespace loonie::lsp {

// For the word between these two offsets in the text of the file, which can be empty.
Json completions(const std::string& path, const Workspace& workspace, size_t begin, size_t end);

}  // namespace loonie::lsp
