#include "explain.h"

#include <cctype>
#include <iostream>

#include "explain_native.h"
#include "optimizer.h"
#include "register_use.h"
#include "session.h"
#include "stage.h"
#include "syntax/lexer.h"

namespace loonie {
namespace {

Json registers(const std::vector<Reg>& list) {
  Json::Array out;
  for (Reg reg : list) out.push_back(static_cast<int>(reg));
  return out;
}

// Only the kinds a reader tells apart; the text shows the rest.
std::string_view kindOf(const Token& token) {
  switch (token.kind) {
    case Tok::End: return "end";
    case Tok::Identifier: return "name";
    case Tok::Int: return "int";
    case Tok::Float: return "float";
    case Tok::String:
    case Tok::TextStart:
    case Tok::TextMiddle:
    case Tok::TextEnd: return "string";
    case Tok::Char: return "char";
    default: return std::isalpha(static_cast<unsigned char>(token.text[0])) ? "keyword" : "symbol";
  }
}

Json tokenRows(const std::vector<Token>& tokens) {
  Json::Array rows;
  for (const Token& token : tokens) {
    rows.push_back(Json::Object{
        {"at", place(token.loc)}, {"kind", kindOf(token)}, {"text", token.text}});
  }
  return rows;
}

Json treeRows(const Block& program) {
  Json::Array rows;
  for (const TreeLine& line : describeTree(program)) {
    rows.push_back(Json::Object{{"at", place(line.loc)},
                                {"depth", line.depth},
                                {"text", line.text},
                                {"type", line.type}});
  }
  return rows;
}

Json functionRows(const Program& program) {
  FunctionList functions;
  for (const auto& proto : program.functions) {
    std::vector<RegisterUse> uses = registerUse(*proto, program);
    Json::Array rows;
    for (size_t i = 0; i < proto->code.size(); ++i) {
      InstrText text = describe(*proto, i, program);
      Json::Object row{{"label", std::to_string(i)},
                       {"text", text.name},
                       {"operands", std::move(text.operands)},
                       {"note", std::move(text.note)},
                       {"reads", registers(uses[i].reads)},
                       {"writes", registers(uses[i].writes)},
                       {"live", registers(uses[i].liveAfter)}};
      if (isInProgram(proto->locs[i])) row.push_back({"at", place(proto->locs[i])});
      rows.push_back(std::move(row));
    }
    std::string note = plural(proto->paramCount, "parameter") + ", " +
                       plural(proto->registerCount, "register");
    if (!proto->captures.empty()) note += ", captures " + std::to_string(proto->captures.size());
    functions.add({{"name", proto->name},
                   {"note", std::move(note)},
                   {"registers", proto->registerCount},
                   {"references", registers(proto->refRegisters)},
                   {"rows", std::move(rows)}},
                  isImported(proto->locs[0]));
  }
  return std::move(functions).take();
}

void addTokens(Stage& stage, const std::vector<Token>& tokens) {
  stage.add("", "", "tokens", tokenRows(tokens), tokens.size());
}

// How far the compiler goes: every pass before the bytecode off, to add them one by one.
Options withoutPasses() {
  Options options;
  options.foldConstants = options.removeDeadCode = options.peephole = false;
  return options;
}

void addTrees(Stage& stage, const Source& source) {
  Session session(withoutPasses(), std::cout);
  Block tree = session.analyze(session.add(source.name, source.text, source.directory));
  auto add = [&](std::string title, std::string note) {
    Json rows = treeRows(tree);
    size_t count = rows.asArray().size();
    if (rows.dump().find("Block with exit") != std::string::npos) {
      note += " Leave 0 jumps behind the nearest Block with exit, and Leave 1 behind the one "
              "around that.";
    }
    stage.add(std::move(title), std::move(note), "tree", std::move(rows), count);
  };
  add("Checked", "Every expression has a type, and shorthand such as += is spelled out.");
  foldConstants(tree, /*repl=*/false);
  add("Constants folded", "Operations on literals are computed, and variables that never change "
                          "are replaced by their value.");
  removeDeadCode(tree);
  add("Dead code removed", "Unused constants, branches that never run and statements after a "
                           "return are gone.");
}

void addBytecode(Stage& stage, const Source& source) {
  for (bool peephole : {false, true}) {
    Options options;
    options.peephole = peephole;
    Session session(options, std::cout);
    session.compile(session.add(source.name, source.text, source.directory));
    const Program& bytecode = session.program();
    size_t count = 0;
    for (const auto& function : bytecode.functions) count += function->code.size();
    stage.add(peephole ? "After the peephole pass" : "Compiled",
              peephole ? "Short patterns of instructions are replaced by cheaper ones."
                       : "One pass over the tree. Every instruction is 32 bits wide.",
              "functions", functionRows(bytecode), count);
  }
}

Json diagnosticRow(const Diagnostic& diagnostic) {
  Json::Array labels;
  for (const Diagnostic::Label& label : diagnostic.labels) {
    labels.push_back(Json::Object{{"at", place(label.loc)}, {"text", label.text}});
  }
  return Json::Object{{"code", codeNumber(diagnostic.code)},
                      {"at", place(diagnostic.loc)},
                      {"message", diagnostic.message},
                      {"help", diagnostic.help},
                      {"labels", std::move(labels)}};
}

}  // namespace

Json explain(const Source& source) {
  Stage lexed("tokens", "Tokens", "tokens");
  Stage tree("tree", "Typed tree", "nodes");
  Stage bytecode("bytecode", "Bytecode", "instructions");
  Stage ir("ir", "SSA form", "instructions");
  Stage assembly("assembly", "Assembly", "instructions", Stage::Versions::Alternatives);
  Json::Array errors;
  std::string refused;
  try {
    Diagnostics diagnostics;
    std::vector<Token> tokens = tokenize(source, diagnostics);
    diagnostics.throwIfAny();
    addTokens(lexed, tokens);
    addTrees(tree, source);
    addBytecode(bytecode, source);
    addNativeStages(ir, assembly, source);
  } catch (const CompileError& error) {
    if (error.diagnostics[0].code == Code::NotInNativeBackend) {
      refused = error.diagnostics[0].message;
    } else {
      for (const auto& diagnostic : error.diagnostics) errors.push_back(diagnosticRow(diagnostic));
    }
  }
  Json::Array stages;
  for (Stage* stage : {&lexed, &tree, &bytecode, &ir, &assembly}) stages.push_back(std::move(*stage).take());
  return Json::Object{{"diagnostics", std::move(errors)}, {"stages", std::move(stages)}, {"refused", refused}};
}

}  // namespace loonie
