// Files have addresses such as file:///home/me/my%20program.loonie in the protocol.
#pragma once

#include <string>
#include <string_view>

namespace loonie::lsp {

// The address itself if it is not a file, as for a text that has not been saved yet.
std::string pathOf(std::string_view uri);
std::string uriOf(std::string_view path);

}  // namespace loonie::lsp
