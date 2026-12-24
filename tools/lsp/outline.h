// The outline of a program: its declarations, each with the ones inside it.
#pragma once

#include "json.h"
#include "lsp/positions.h"
#include "syntax/syntax.h"

namespace loonie::lsp {

Json outline(const syntax::Block& program, const Positions& positions);

}  // namespace loonie::lsp
