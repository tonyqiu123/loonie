// Messages of the Language Server Protocol: JSON with a header that gives its length.
#pragma once

#include <istream>
#include <optional>
#include <ostream>

#include "json.h"

namespace loonie::lsp {

// The next message, or nothing at the end of the input. Throws JsonError if it cannot
// be read. After an error in the JSON itself, the next call reads the next message.
std::optional<Json> readMessage(std::istream& in);

void writeMessage(std::ostream& out, const Json& message);

}  // namespace loonie::lsp
