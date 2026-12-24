#include "lsp/lsp_command.h"

#include <iostream>

#include "lsp/connection.h"
#include "lsp/server.h"

namespace loonie {

// Editors may add arguments such as --stdio. The only one that means something is --help.
int lspCommand(const std::vector<std::string>& args) {
  if (args == std::vector<std::string>{"--help"}) {
    std::cout << "usage: loonie lsp\n\n"
                 "Speaks the Language Server Protocol over stdin and stdout. An editor starts it.\n";
    return 0;
  }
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
