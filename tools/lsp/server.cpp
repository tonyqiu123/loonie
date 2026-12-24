#include "lsp/server.h"

#include "format.h"
#include "lsp/uri.h"

namespace loonie::lsp {
namespace {

// Error codes of JSON-RPC.
constexpr int kMethodNotFound = -32601;
constexpr int kInvalidParams = -32602;
constexpr int kRequestFailed = -32803;

}  // namespace

const std::map<std::string, Server::Method, std::less<>> Server::kMethods = {
    {"initialize", &Server::initialize},
    {"shutdown", &Server::shutdown},
    {"exit", &Server::exit},
    {"textDocument/didOpen", &Server::didOpen},
    {"textDocument/didChange", &Server::didChange},
    {"textDocument/didSave", &Server::didSave},
    {"textDocument/didClose", &Server::didClose},
    {"textDocument/documentSymbol", &Server::documentSymbol},
    {"textDocument/formatting", &Server::formatting},
    {"textDocument/hover", &Server::hover},
    {"textDocument/definition", &Server::definition},
    {"textDocument/references", &Server::references},
    {"textDocument/prepareRename", &Server::prepareRename},
    {"textDocument/rename", &Server::rename},
    {"textDocument/completion", &Server::completion},
};

void Server::handle(const Json& message) {
  const Json& id = message["id"];
  bool isRequest = !id.isNull();
  auto reply = [&](std::string field, Json value) {
    if (isRequest) {
      send_(Json::Object{{"jsonrpc", "2.0"}, {"id", id}, {std::move(field), std::move(value)}});
    }
  };
  auto fail = [&](int code, std::string text) {
    reply("error", Json::Object{{"code", code}, {"message", std::move(text)}});
  };
  if (!message["method"].isString()) return;  // an answer, but this server asks nothing
  const std::string& name = message["method"].asString();
  auto method = kMethods.find(name);
  if (method == kMethods.end()) return fail(kMethodNotFound, "unknown method " + name);
  try {
    reply("result", (this->*method->second)(message["params"]));
  } catch (const JsonError& error) {
    fail(kInvalidParams, error.what());
  } catch (const Refusal& refusal) {
    fail(kRequestFailed, refusal.what());
  }
}

// --- Starting and stopping ---

Json Server::initialize(const Json& params) {
  if (params["rootUri"].isString()) workspace_.setRoot(pathOf(params["rootUri"].asString()));
  constexpr int kFullText = 1;  // the editor sends the whole text after a change
  Json::Object sync{{"openClose", true}, {"change", kFullText}, {"save", true}};
  return Json::Object{{"capabilities",
                       Json::Object{{"textDocumentSync", std::move(sync)},
                                    {"documentSymbolProvider", true},
                                    {"documentFormattingProvider", true},
                                    {"hoverProvider", true},
                                    {"definitionProvider", true},
                                    {"referencesProvider", true},
                                    {"renameProvider", Json::Object{{"prepareProvider", true}}},
                                    {"completionProvider",
                                     Json::Object{{"triggerCharacters", Json::Array{"."}}}}}},
                      {"serverInfo", Json::Object{{"name", "loonie"}}}};
}

Json Server::shutdown(const Json&) {
  shutDown_ = true;
  return {};
}

Json Server::exit(const Json&) {
  done_ = true;
  return {};
}

// --- Documents ---

const Document* Server::document(const Json& params) {
  const std::string& uri = params["textDocument"]["uri"].asString();
  if (stale_.contains(uri)) check(uri);
  auto found = documents_.find(uri);
  return found == documents_.end() ? nullptr : &found->second;
}

void Server::check(const std::string& uri) {
  stale_.erase(uri);
  documents_.erase(uri);
  auto [entry, _] = documents_.try_emplace(uri, uri, texts_.at(uri), workspace_);
  publish(uri, entry->second.diagnostics());
}

void Server::checkStale() {
  while (!stale_.empty()) check(std::string(*stale_.begin()));
}

void Server::publish(const std::string& uri, Json diagnostics) {
  send_(Json::Object{
      {"jsonrpc", "2.0"},
      {"method", "textDocument/publishDiagnostics"},
      {"params", Json::Object{{"uri", uri}, {"diagnostics", std::move(diagnostics)}}}});
}

void Server::update(const std::string& uri, std::string text) {
  if (std::string path = pathOf(uri); !path.empty()) workspace_.write(path, text);
  texts_[uri] = std::move(text);
  for (const auto& [other, _] : texts_) stale_.insert(other);
  check(uri);
}

Json Server::didOpen(const Json& params) {
  const Json& document = params["textDocument"];
  update(document["uri"].asString(), document["text"].asString());
  return {};
}

Json Server::didChange(const Json& params) {
  const Json::Array& changes = params["contentChanges"].asArray();
  if (!changes.empty()) {
    update(params["textDocument"]["uri"].asString(), changes.back()["text"].asString());
  }
  return {};
}

Json Server::didSave(const Json&) {
  checkStale();
  return {};
}

// From now on the file on disk counts, and it can be older.
Json Server::didClose(const Json& params) {
  const std::string& uri = params["textDocument"]["uri"].asString();
  workspace_.close(pathOf(uri));
  texts_.erase(uri);
  documents_.erase(uri);
  for (const auto& [other, _] : texts_) stale_.insert(other);
  stale_.erase(uri);
  publish(uri, Json::Array{});
  return {};
}

// --- Questions ---

Json Server::documentSymbol(const Json& params) {
  const Document* document = this->document(params);
  return document ? document->symbols() : Json();
}

Json Server::formatting(const Json& params) {
  const Document* document = this->document(params);
  return document ? document->formatted() : Json();
}

Json Server::hover(const Json& params) {
  const Document* document = this->document(params);
  return document ? document->hover(params["position"]) : Json();
}

Json Server::definition(const Json& params) {
  const Document* document = this->document(params);
  return document ? document->definition(params["position"]) : Json();
}

Json Server::references(const Json& params) {
  const Document* document = this->document(params);
  bool withDeclaration = params["context"]["includeDeclaration"].asBool();
  return document ? document->references(params["position"], withDeclaration) : Json();
}

Json Server::prepareRename(const Json& params) {
  const Document* document = this->document(params);
  return document ? document->renameable(params["position"]) : Json();
}

Json Server::rename(const Json& params) {
  const Document* document = this->document(params);
  return document ? document->rename(params["position"], params["newName"].asString()) : Json();
}

Json Server::completion(const Json& params) {
  const Document* document = this->document(params);
  return document ? document->completion(params["position"]) : Json();
}

}  // namespace loonie::lsp
