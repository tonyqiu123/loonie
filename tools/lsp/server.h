// The language server: answers the messages of an editor. It knows nothing about how
// they travel, so the tests can call it directly.
#pragma once

#include <functional>
#include <map>
#include <set>
#include <string>

#include "json.h"
#include "lsp/document.h"

namespace loonie::lsp {

class Server {
 public:
  explicit Server(std::function<void(const Json&)> send) : send_(std::move(send)) {}

  void handle(const Json& message);

  // Set by the "exit" notification, with the exit code that the protocol asks for.
  bool isDone() const { return done_; }
  int exitCode() const { return shutDown_ ? 0 : 1; }

 private:
  using Method = Json (Server::*)(const Json& params);
  static const std::map<std::string, Method, std::less<>> kMethods;

  Json initialize(const Json& params);
  Json shutdown(const Json& params);
  Json exit(const Json& params);
  Json didOpen(const Json& params);
  Json didChange(const Json& params);
  Json didSave(const Json& params);
  Json didClose(const Json& params);
  Json documentSymbol(const Json& params);
  Json formatting(const Json& params);
  Json hover(const Json& params);
  Json definition(const Json& params);
  Json references(const Json& params);
  Json prepareRename(const Json& params);
  Json rename(const Json& params);
  Json completion(const Json& params);

  // Null if the editor has not opened it.
  const Document* document(const Json& params);
  // The editor has a new text for a file.
  void update(const std::string& uri, std::string text);
  // Analyzes an open file and tells the editor what is wrong with it.
  void check(const std::string& uri);
  void checkStale();
  void publish(const std::string& uri, Json diagnostics);

  std::function<void(const Json&)> send_;
  Workspace workspace_;
  std::map<std::string, std::string> texts_;   // of the open files, by URI
  std::map<std::string, Document> documents_;  // what is known about them
  // Files whose analysis is older than a change in another one. To repeat all of them at
  // every key would be slow, so it waits until somebody asks about one or saves.
  std::set<std::string> stale_;
  bool shutDown_ = false;
  bool done_ = false;
};

}  // namespace loonie::lsp
