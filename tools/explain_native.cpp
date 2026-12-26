#include "explain_native.h"

#include <algorithm>
#include <array>
#include <format>
#include <iostream>
#include <memory>
#include <set>

#include "native/build.h"

namespace loonie {
namespace {

struct PassNote {
  std::string_view pass, note;
};

constexpr std::array kPassNotes = {
    PassNote{"lower", "Basic blocks that end in a jump or a branch. Every check is an instruction, "
                      "and local variables are still places in memory."},
    PassNote{"mem2reg", "Local variables become values that are defined once. Where control flow "
                        "meets, a phi picks the value."},
    PassNote{"simplify-cfg", "Branches with a known outcome become jumps, and blocks that always "
                             "follow each other are joined."},
    PassNote{"gvn", "Global value numbering: nothing is computed, checked or read from memory twice "
                    "if the first result still holds."},
    PassNote{"sccp", "Sparse conditional constant propagation finds values that are always the same, "
                     "also through loops and branches."},
    PassNote{"strength-reduction", "Division and remainder by a constant become a multiplication or "
                                   "shifts, which are many times faster."},
    PassNote{"dce", "Instructions whose result nobody needs are gone."},
    PassNote{"loop-recursion", "Where a function ends by calling itself, it jumps to its start instead, "
                               "and only every hundredth time there is a call. A sum of such "
                               "calls is added up on the way."},
    PassNote{"inline", "Calls of small functions are replaced by the body of the function."},
    PassNote{"loop-rotation", "Loops test at the end instead of the start, which saves a jump in every "
                              "round. A copy of the test stays in front."},
    PassNote{"scalar-replacement", "Objects that never leave the function are replaced by their "
                                   "contents, so they need no memory."},
    PassNote{"string-equality", "A comparison with a text looks at the length first, which nearly "
                                "always settles it, and at the bytes of a short text."},
    PassNote{"jump-threading", "Where the way here settles a test, control goes straight on to "
                               "the right side."},
    PassNote{"string-building", "A loop that only appends to a string writes into one buffer. The "
                                "string itself is made at the end."},
    PassNote{"licm", "Work that gives the same result in every round moves out of its loop."},
    PassNote{"check-elimination", "Checks that cannot fail are gone, most of all the bounds checks "
                                  "of loops that stay inside an array."},
    PassNote{"array-lengths", "Where a loop pushes to an array, the length stays in a register and "
                              "goes back into the array behind the loop."},
    PassNote{"array-room", "Where every round of a counting loop pushes, an array that has to grow "
                           "makes room for all rounds that are left, up to 4096 bytes."},
    PassNote{"if-conversion", "Where two ways differ only in a value, both are computed and a select "
                              "picks one, so the processor has no branch to guess."},
    PassNote{"vector-loops", "Where a loop treats all numbers of an array alike, a second loop in "
                             "front of it does four rounds at once, without any checks."},
    PassNote{"count-bytes", "Where a loop only counts characters, a second loop in front of it "
                            "compares sixteen at once."},
    PassNote{"last-round", "What one round has computed, read or written stays in a register if the "
                           "next round needs it again."},
    PassNote{"float-pairs", "Where two neighbouring fields are treated alike, one instruction "
                            "calculates with both floats at once."},
    PassNote{"early-work", "Products that do not need the result of a division or a root go in front "
                           "of it, because it takes long."},
    PassNote{"bypass-checks", "Everything uses the operand of a check and not its result, so a "
                              "checked value needs one register. Nothing may move after this."},
};

// Lines without an indent are the names of blocks and labels.
bool isLabel(const ir::Line& line) { return !line.text.starts_with(' '); }

// "  %3: i64 = add %1, %2" and "  add x0, x1, x2", cut into their columns.
Json listingRow(const ir::Line& line) {
  Json::Object row;
  if (isInProgram(line.loc)) row.push_back({"at", place(line.loc)});
  if (isLabel(line)) {
    size_t colon = line.text.find(':');
    row.push_back({"block", line.text.substr(0, colon)});
    if (size_t note = line.text.find("from ", colon); note != line.text.npos) {
      row.push_back({"note", line.text.substr(note)});
    }
    return row;
  }
  std::string_view text = line.text;
  text.remove_prefix(text.find_first_not_of(' '));
  if (size_t equals = text.find(" = "); text.starts_with('%') && equals != text.npos) {
    row.push_back({"result", text.substr(0, equals)});
    text.remove_prefix(equals + 3);
  }
  size_t space = std::min(text.find(' '), text.size());
  row.push_back({"text", text.substr(0, space)});
  if (space < text.size()) row.push_back({"operands", text.substr(space + 1)});
  return row;
}

struct Listing {
  Json::Array rows;
  size_t instructions = 0;

  void add(const ir::Line& line) {
    rows.push_back(listingRow(line));
    instructions += !isLabel(line) && !line.text.starts_with("  .");
  }
};

struct Module {
  Json::Array functions;
  size_t instructions = 0;
};

Module describeModule(const ir::Module& module) {
  FunctionList functions;
  size_t instructions = 0;
  for (const auto& function : module.functions) {
    std::vector<ir::Line> lines = ir::describe(*function);
    Listing listing;
    // Without the first line, which has the signature, and the last, which is a brace.
    for (size_t i = 1; i + 1 < lines.size(); ++i) listing.add(lines[i]);
    std::string signature = lines[0].text.substr(lines[0].text.find('('));
    signature.resize(signature.rfind(" {"));
    functions.add({{"name", function->name},
                   {"note", signature + ", " + plural(function->blocks.size(), "block")},
                   {"rows", std::move(listing.rows)}},
                  isImported(function->loc));
    instructions += listing.instructions;
  }
  return {std::move(functions).take(), instructions};
}

void addAssembly(Stage& stage, std::string name, std::string note, const ir::Module& module,
                 const native::Target& target) {
  // The generated code of a function has nothing but the name in common with it.
  std::set<std::string> imported;
  for (const auto& function : module.functions) {
    if (isImported(function->loc)) imported.insert(function->name);
  }
  FunctionList functions;
  size_t instructions = 0;
  for (const auto& part : native::generate(module, target).functions) {
    Listing listing;
    for (const ir::Line& line : part.lines) listing.add(line);
    functions.add({{"name", part.name},
                   {"note", plural(listing.instructions, "instruction")},
                   {"rows", std::move(listing.rows)}},
                  imported.contains(part.name));
    instructions += listing.instructions;
  }
  stage.add(std::move(name), std::move(note), "functions", std::move(functions).take(), instructions);
}

}  // namespace

std::string_view passNote(std::string_view pass) {
  for (const PassNote& entry : kPassNotes) {
    if (entry.pass == pass) return entry.note;
  }
  return "";
}

void addNativeStages(Stage& ir, Stage& assembly, const Source& source) {
  native::BuildOptions options;
  options.passes.comparesPairsOfInts = false;  // the IR is for both processors below
  std::string before;
  options.passes.observer = [&](std::string_view pass, const ir::Module& module) {
    std::string after = ir::dump(module);
    if (after == before) {
      ir.addIdle(std::string(pass));
      return;
    }
    before = std::move(after);
    Module now = describeModule(module);
    ir.add(std::string(pass), std::string(passNote(pass)), "functions", std::move(now.functions),
           now.instructions);
  };
  Session session({}, std::cout);
  const Source& program = session.add(source.name, source.text, source.directory);
  std::unique_ptr<ir::Module> module = native::compileToIr(session, program, options);
  using native::Target;
  addAssembly(assembly, "arm64", "For Linux on 64-bit ARM.", *module,
              native::arm64(Target::System::Linux));
  addAssembly(assembly, "x86-64", "For Linux on 64-bit Intel and AMD.", *module,
              native::x64(Target::System::Linux));
}

}  // namespace loonie
