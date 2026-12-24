// Parser: recursive descent for statements, Pratt parsing for expressions.
#pragma once

#include <vector>

#include "ast.h"
#include "lexer.h"

namespace loonie {

// With `lastSemicolonOptional` the final ';' may be left out. The REPL uses it
// so that typing `1 + 2` works.
Block parse(const std::vector<Token>& tokens, bool lastSemicolonOptional = false);

}  // namespace loonie
