#include "lsp/lsp_command.h"

#include <iostream>

#include "lsp/connection.h"
#include "lsp/server.h"

namespace loonie {

int lspCommand(const std::vector<std::string>&) {
  lsp::Server server([](const Json& message) { lsp::writeMessage(std::cout, message); });
  while (!server.isDone()) {
    try {
      std::optional<Json> message = lsp::readMessage(std::cin);
      if (!message) return 1;  // the editor is gone without a goodbye
      server.handle(*message);
    } catch (const JsonError& error) {
      std::cerr << "loonie lsp: " << error.what() << "\n";
    }
  }
  return server.exitCode();
}

}  // namespace loonie
