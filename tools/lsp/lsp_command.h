// `loonie lsp`: the language server for editors, over standard input and output.
#pragma once

#include <string>
#include <vector>

namespace loonie {

int lspCommand(const std::vector<std::string>& args);

}  // namespace loonie
