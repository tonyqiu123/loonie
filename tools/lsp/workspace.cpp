#include "lsp/workspace.h"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <iterator>
#include <system_error>
#include <vector>

#include "lsp/uri.h"
#include "standard_library.h"
#include "syntax/lexer.h"
#include "syntax/parser.h"

namespace loonie::lsp {
namespace {

// "/a/b/" for "/a/b/c" and for "/a/b/c/"
std::string folderOf(std::string path) {
  if (path.ends_with('/')) path.pop_back();
  path.resize(path.rfind('/') + 1);
  return path;
}

bool isTest(const std::string& path) { return path.ends_with("_test.loonie"); }

}  // namespace

std::string pathOf(const Source& source) {
  if (!source.directory.starts_with('/')) return source.name;  // of the library, or not saved
  return source.directory + source.name.substr(source.name.rfind('/') + 1);
}

void Workspace::setRoot(std::string folder) {
  root_ = std::move(folder);
  if (!root_.empty() && !root_.ends_with('/')) root_ += '/';
}

// Where the folder std/ is: in this repository, or in a copy for each version of the library.
// It is "" if there is no place for a copy.
std::string Workspace::libraryFolder() const {
  bool isHere = !root_.empty() && std::filesystem::exists(root_ + "std/prelude/core.loonie");
  if (isHere) return root_;
  static const size_t version = [] {
    std::string all;
    for (const StandardFile& file : standardFiles()) all += file.text;
    return std::hash<std::string>()(all);
  }();
  const char* cache = std::getenv("XDG_CACHE_HOME");
  const char* home = std::getenv("HOME");
  if (!cache && !home) return "";
  std::string folder = cache ? cache : std::string(home) + "/.cache";
  return std::format("{}/loonie/{:x}/", folder, version);
}

std::string Workspace::pathOf(std::string_view uri) const {
  std::string path = lsp::pathOf(uri);
  std::string library = libraryFolder();
  if (library.empty() || !path.starts_with(library)) return path;
  std::string name = path.substr(library.size());
  auto isIt = [&](const StandardFile& file) { return loonie::pathOf(file) == name; };
  return std::ranges::any_of(standardFiles(), isIt) ? name : path;
}

std::string Workspace::uriOf(const std::string& path) const {
  if (!isStandard(path)) return path.starts_with('/') ? lsp::uriOf(path) : path;
  std::string library = libraryFolder();
  if (library.empty()) return "";
  std::string onDisk = library + path;
  std::error_code problem;
  if (!std::filesystem::exists(onDisk, problem)) {
    std::filesystem::create_directories(folderOf(onDisk), problem);
    std::ofstream(onDisk, std::ios::binary) << read(path).text;
    // Nobody should change it by accident, because the compiler would not notice.
    auto write = std::filesystem::perms::owner_write | std::filesystem::perms::group_write;
    std::filesystem::permissions(onDisk, write, std::filesystem::perm_options::remove, problem);
  }
  return std::filesystem::exists(onDisk, problem) ? lsp::uriOf(onDisk) : "";
}

void Workspace::write(const std::string& path, std::string text) {
  bool isNew = !texts_.contains(path);
  std::set<std::string> before = isNew ? std::set<std::string>() : importsOf(path);
  texts_[path] = std::move(text);
  if (isNew || importsOf(path) != before) starts_.clear();
}

void Workspace::close(const std::string& path) {
  texts_.erase(path);
  starts_.clear();
}

Source Workspace::sourceOf(const std::string& path, std::string text) const {
  if (isStandard(path)) return {path, std::move(text), 0, folderOf(path)};
  std::string folder = folderOf(path);
  bool isInside = !root_.empty() && path.starts_with(root_);
  return {path.substr(isInside ? root_.size() : folder.size()), std::move(text), 0, folder};
}

Source Workspace::read(const std::string& path) const {
  if (auto open = texts_.find(path); open != texts_.end()) return sourceOf(path, open->second);
  for (const StandardFile& file : standardFiles()) {
    if (loonie::pathOf(file) == path) return sourceOf(path, std::string(file.text));
  }
  std::ifstream file(path, std::ios::binary);
  return sourceOf(path, std::string(std::istreambuf_iterator<char>(file), {}));
}

const std::vector<std::string>& Workspace::startsOf(const std::string& path) const {
  auto [starts, isNew] = starts_.try_emplace(path);
  if (isNew) starts->second = findStarts(path);
  return starts->second;
}

std::vector<std::string> Workspace::findStarts(const std::string& path) const {
  if (root_.empty() || !path.starts_with(root_)) return {path};
  // An import leads down or sideways, so the start is in the folder of the file or above.
  std::vector<std::string> above;
  for (std::string folder = folderOf(path);; folder = folderOf(folder)) {
    std::error_code ignored;
    for (const auto& entry : std::filesystem::directory_iterator(folder, ignored)) {
      if (entry.path().extension() == ".loonie") above.push_back(entry.path().string());
    }
    if (folder == root_) break;
  }

  std::map<std::string, std::set<std::string>> imports;
  auto reachedFrom = [&](const std::string& start) {
    std::set<std::string> reached;
    std::vector<std::string> todo{start};
    while (!todo.empty()) {
      std::string file = std::move(todo.back());
      todo.pop_back();
      auto [found, isNew] = imports.try_emplace(file);
      if (isNew) found->second = importsOf(file);
      for (const std::string& next : found->second) {
        if (reached.insert(next).second) todo.push_back(next);
      }
    }
    return reached;
  };
  std::vector<std::string> starts;
  std::set<std::string> imported;
  for (const std::string& file : above) {
    std::set<std::string> reached = reachedFrom(file);
    if (!reached.contains(path)) continue;
    starts.push_back(file);
    imported.merge(reached);
  }
  std::erase_if(starts, [&](const std::string& file) { return imported.contains(file); });
  if (starts.empty()) return {path};
  // A test may know only a part of the program.
  std::ranges::sort(starts, {}, [](const auto& file) { return std::pair(isTest(file), file); });
  return starts;
}

std::set<std::string> Workspace::importsOf(const std::string& path) const {
  Source source = read(path);
  Diagnostics ignored;
  std::set<std::string> result;
  for (const syntax::StmtPtr& stmt : parse(tokenize(source, ignored), ignored)) {
    const auto* import = std::get_if<syntax::ImportStmt>(&stmt->node);
    if (!import || import->path[0] == "std") continue;
    std::string name;
    for (const std::string& part : import->path) name += (name.empty() ? "" : "/") + part;
    for (std::string folder = source.directory;; folder = folderOf(folder)) {
      std::string file = folder + name + ".loonie";
      if (texts_.contains(file) || std::filesystem::exists(file)) {
        result.insert(file);
        break;
      }
      if (folder == root_ || folder.size() <= root_.size()) break;
    }
  }
  return result;
}

}  // namespace loonie::lsp
