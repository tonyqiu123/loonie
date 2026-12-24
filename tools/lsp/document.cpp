#include "lsp/document.h"

#include <iostream>

#include "format.h"
#include "session.h"
#include "syntax/lexer.h"
#include "syntax/parser.h"

namespace loonie::lsp {
namespace {

// Numbers from the protocol.
enum class SymbolKind {
  Method = 6,
  Field = 8,
  Enum = 10,
  Interface = 11,
  Function = 12,
  Variable = 13,
  Constant = 14,
  Object = 19,
  EnumMember = 22,
  Struct = 23,
};
constexpr int kError = 1;

// The outline of a program: its declarations, each with the ones inside it.
class Outline {
 public:
  explicit Outline(const Positions& positions) : positions_(positions) {}

  Json::Array of(const syntax::Block& block) const {
    Json::Array out;
    for (const syntax::StmtPtr& stmt : block) {
      std::visit([&](const auto& node) { add(out, node, *stmt); }, stmt->node);
    }
    return out;
  }

 private:
  void add(Json::Array& out, const syntax::Ident& name, SymbolKind kind, const Json& range,
           Json::Array children = {}) const {
    out.push_back(Json::Object{{"name", name.text},
                               {"kind", static_cast<int>(kind)},
                               {"range", range},
                               {"selectionRange", positions_.range(name.loc)},
                               {"children", std::move(children)}});
  }

  void add(Json::Array& out, const syntax::FnStmt& n, const syntax::Stmt& s) const {
    // Only the functions inside a function are worth a line, not its variables.
    Json::Array inside;
    for (const syntax::StmtPtr& stmt : n.function->body) {
      if (const auto* fn = std::get_if<syntax::FnStmt>(&stmt->node)) add(inside, *fn, *stmt);
    }
    add(out, n.function->name, SymbolKind::Function, positions_.range(s.range), std::move(inside));
  }
  void add(Json::Array& out, const syntax::StructStmt& n, const syntax::Stmt& s) const {
    Json::Array fields;
    for (const syntax::Param& field : n.fields) {
      add(fields, field.name, SymbolKind::Field, positions_.range(field.name.loc));
    }
    add(out, n.name, SymbolKind::Struct, positions_.range(s.range), std::move(fields));
  }
  void add(Json::Array& out, const syntax::EnumStmt& n, const syntax::Stmt& s) const {
    Json::Array variants;
    for (const syntax::EnumStmt::Variant& variant : n.variants) {
      add(variants, variant.name, SymbolKind::EnumMember, positions_.range(variant.name.loc));
    }
    add(out, n.name, SymbolKind::Enum, positions_.range(s.range), std::move(variants));
  }
  void add(Json::Array& out, const syntax::ImplStmt& n, const syntax::Stmt& s) const {
    // An impl has no name. The outline shows what comes before its brace: impl<T> Stack<T>
    std::string_view text = positions_.text(s.range);
    text = text.substr(0, text.find('{'));
    text = text.substr(0, text.find_last_not_of(" \n") + 1);
    add(out, {n.type.loc, std::string(text)}, SymbolKind::Object, positions_.range(s.range),
        methods(n.functions));
  }
  void add(Json::Array& out, const syntax::InterfaceStmt& n, const syntax::Stmt& s) const {
    add(out, n.name, SymbolKind::Interface, positions_.range(s.range), methods(n.functions));
  }
  void add(Json::Array& out, const syntax::LetStmt& n, const syntax::Stmt& s) const {
    add(out, n.name, SymbolKind::Variable, positions_.range(s.range));
  }
  void add(Json::Array& out, const syntax::ConstStmt& n, const syntax::Stmt& s) const {
    add(out, n.name, SymbolKind::Constant, positions_.range(s.range));
  }
  template <typename Other>
  void add(Json::Array&, const Other&, const syntax::Stmt&) const {}

  Json::Array methods(const std::vector<std::unique_ptr<syntax::Function>>& functions) const {
    Json::Array out;
    for (const auto& function : functions) {
      add(out, function->name, SymbolKind::Method, positions_.range(function->name.loc));
    }
    return out;
  }

  const Positions& positions_;
};

}  // namespace

Document::Document(std::string uri, std::string text)
    : uri_(std::move(uri)), source_{"document", std::move(text)}, positions_(source_.text) {
  Diagnostics diagnostics;
  program_ = parse(tokenize(source_, diagnostics), diagnostics);
  Session session({}, std::cerr);
  try {
    session.analyze(session.add(source_.name, source_.text));
  } catch (const CompileError& error) {
    errors_ = error.diagnostics;
  }
}

Json Document::location(Loc loc) const {
  return Json::Object{{"uri", uri_}, {"range", positions_.range(loc)}};
}

Json Document::diagnostics() const {
  Json::Array out;
  for (const Diagnostic& error : errors_) {
    Json::Array related;
    for (const Diagnostic::Label& label : error.labels) {
      related.push_back(Json::Object{{"location", location(label.loc)}, {"message", label.text}});
    }
    std::string message = error.message;
    if (!error.help.empty()) message += "\nhelp: " + error.help;
    out.push_back(Json::Object{{"range", positions_.range(error.loc)},
                               {"severity", kError},
                               {"code", codeNumber(error.code)},
                               {"source", "loonie"},
                               {"message", std::move(message)},
                               {"relatedInformation", std::move(related)}});
  }
  return out;
}

Json Document::symbols() const { return Outline(positions_).of(program_); }

Json Document::formatted() const {
  // Null tells the editor that there is nothing to do. A program with a syntax error
  // cannot be formatted, and its errors are on the screen already.
  try {
    std::string text = format(source_);
    if (text == source_.text) return {};
    return Json::Array{Json::Object{{"range", positions_.range(0, source_.text.size())},
                                    {"newText", std::move(text)}}};
  } catch (const CompileError&) {
    return {};
  }
}

}  // namespace loonie::lsp
