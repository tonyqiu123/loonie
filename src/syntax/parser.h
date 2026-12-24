// Parser: recursive descent for statements, Pratt parsing for expressions.
#pragma once

#include <set>
#include <string>
#include <vector>

#include "diagnostics.h"
#include "syntax/lexer.h"
#include "syntax/syntax.h"

namespace loonie {

// After an error the parser continues with the next statement, so the result is
// complete only if nothing was reported.
syntax::Block parse(std::vector<Token> tokens, Diagnostics& diagnostics);

// One input of a REPL. The final ';' may be left out, so that typing `1 + 2` works, and
// imports may stand anywhere. `imported` has the names from earlier ones.
syntax::Block parseReplInput(std::vector<Token> tokens, std::set<std::string> imported,
                             Diagnostics& diagnostics);

}  // namespace loonie
