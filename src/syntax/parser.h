// Parser: recursive descent for statements, Pratt parsing for expressions.
#pragma once

#include <vector>

#include "diagnostics.h"
#include "syntax/lexer.h"
#include "syntax/syntax.h"

namespace loonie {

// After an error the parser continues with the next statement, so the result is
// complete only if nothing was reported. With `lastSemicolonOptional` the final
// ';' may be left out. The REPL uses it so that typing `1 + 2` works.
syntax::Block parse(const std::vector<Token>& tokens, Diagnostics& diagnostics,
                    bool lastSemicolonOptional = false);

}  // namespace loonie
