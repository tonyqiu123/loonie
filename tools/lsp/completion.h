// What could be written at a place.
#pragma once

#include "json.h"
#include "source.h"

namespace loonie::lsp {

// For the word between these two offsets, which can be empty.
Json completions(const Source& source, size_t begin, size_t end);

}  // namespace loonie::lsp
