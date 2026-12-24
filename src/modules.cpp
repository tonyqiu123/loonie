#include "modules.h"

#include <algorithm>
#include <format>
#include <fstream>
#include <iterator>
#include <set>
#include <utility>

#include "check/suggest.h"
#include "standard_library.h"
#include "syntax/lexer.h"
#include "syntax/parser.h"

namespace loonie {
namespace {

constexpr std::string_view kStandard = "std/";

// "shapes/circle" for `import shapes.circle;`
std::string pathOf(const syntax::ImportStmt& import) {
  std::string path;
  for (const std::string& part : import.path) path += (path.empty() ? "" : "/") + part;
  return path;
}

bool areUsable(const std::vector<int>& numbers) {
  return std::ranges::none_of(numbers, [](int number) { return number < 0; });
}

// "a/b/" for "a/b/c", and "" for "c"
std::string directoryOf(const std::string& path) { return path.substr(0, path.rfind('/') + 1); }

}  // namespace

std::vector<int> Modules::load(const syntax::Block& program, const Source& from,
                               Diagnostics& diagnostics) {
  std::map<std::string, int> before = loaded_;
  size_t errorsBefore = diagnostics.size();
  std::vector<int> numbers = loadAll(program, from, diagnostics);
  // Without the methods of a file that is missing, the others would seem to be wrong too.
  if (areUsable(numbers)) checker_.checkModules(diagnostics);
  // Somebody at a REPL can correct the files and import them again.
  if (diagnostics.size() > errorsBefore) loaded_ = std::move(before);
  return numbers;
}

std::vector<int> Modules::loadAll(const syntax::Block& program, const Source& from,
                                  Diagnostics& diagnostics) {
  std::vector<int> numbers;
  for (const auto& stmt : program) {
    if (const auto* import = std::get_if<syntax::ImportStmt>(&stmt->node)) {
      numbers.push_back(load(*import, from, diagnostics));
    }
  }
  return numbers;
}

int Modules::load(const syntax::ImportStmt& import, const Source& from,
                  Diagnostics& diagnostics) {
  std::optional<File> file = find(import, from);
  if (!file) {
    reportMissing(import, diagnostics);
    return kFailed;
  }
  std::string path = file->directory + import.path.back();
  auto [entry, isNew] = loaded_.insert({path, kLoading});
  if (!isNew) {
    if (entry->second == kLoading) {
      diagnostics.add({Code::ImportCycle, import.name.loc,
                       std::format("'{}' imports itself, maybe through other files",
                                   pathOf(import)),
                       "move what both need into a file of its own"});
    }
    return entry->second;  // its errors are reported for the first import only
  }

  const Source& source =
      *sources_.add(std::move(file->name), std::move(file->text), std::move(file->directory));
  size_t errorsBefore = diagnostics.size();
  std::vector<Token> tokens = tokenize(source, diagnostics);
  syntax::Block program = parse(std::move(tokens), diagnostics);
  bool isReadable = diagnostics.size() == errorsBefore;
  std::vector<int> imports = loadAll(program, source, diagnostics);
  entry->second = kFailed;
  if (isReadable && areUsable(imports)) {
    bool isStandard = source.name.starts_with(kStandard);
    entry->second = checker_.addModule(std::move(program), imports, isStandard, diagnostics);
  }
  return entry->second;
}

// Next to the file with the import, or in one of the folders above it, up to the one with
// the main file.
std::optional<Modules::File> Modules::find(const syntax::ImportStmt& import,
                                           const Source& from) const {
  std::string path = pathOf(import);
  if (path.starts_with(kStandard)) {
    std::string_view name = std::string_view(path).substr(kStandard.size());
    for (const StandardFile& file : standardFiles()) {
      if (file.name == name && !isPrelude(file)) {
        return File{pathOf(file), directoryOf(path), textOf(file)};
      }
    }
    return std::nullopt;
  }
  // The names of imported files start at the folder of the main file, as in shapes/circle.
  std::string folder = directoryOf(from.name);
  std::string root = from.directory.substr(0, from.directory.size() - folder.size());
  while (true) {
    std::string name = folder + path + ".loonie";
    if (std::optional<std::string> text = read(root + name)) {
      return File{name, directoryOf(root + name), std::move(*text)};
    }
    if (folder.empty()) return std::nullopt;
    folder = directoryOf(folder.substr(0, folder.size() - 1));
  }
}

std::string Modules::textOf(const StandardFile& file) const {
  if (openFiles_) {
    if (auto open = openFiles_->find(pathOf(file)); open != openFiles_->end()) return open->second;
  }
  return std::string(file.text);
}

std::optional<std::string> Modules::read(const std::string& path) const {
  if (openFiles_) {
    if (auto open = openFiles_->find(path); open != openFiles_->end()) return open->second;
  }
  std::ifstream file(path, std::ios::binary);
  if (!file) return std::nullopt;
  return std::string(std::istreambuf_iterator<char>(file), {});
}

void Modules::reportMissing(const syntax::ImportStmt& import, Diagnostics& diagnostics) const {
  std::string path = pathOf(import);
  if (!path.starts_with(kStandard)) {
    diagnostics.add({Code::NoSuchFile, import.name.loc,
                     std::format("there is no file '{}.loonie'", path),
                     "it is looked for next to this file and in the folders above"});
    return;
  }
  std::set<std::string> known;
  for (const StandardFile& file : standardFiles()) {
    if (!isPrelude(file)) known.insert("std." + std::string(file.name));
  }
  std::string name = "std." + path.substr(kStandard.size());
  diagnostics.add({Code::NoSuchFile, import.name.loc,
                   std::format("the standard library has no '{}'", name), suggest(name, known)});
}

}  // namespace loonie
