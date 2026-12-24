#include "native/emit.h"

#include <format>

#include "native/regalloc.h"
#include "native/select.h"

namespace loonie::native {
namespace {

// A string literal in assembler syntax, which knows octal escapes on every system.
std::string quoted(std::string_view text) {
  std::string out = "\"";
  for (unsigned char c : text) {
    if (c < ' ' || c > '~' || c == '"' || c == '\\') {
      out += std::format("\\{:03o}", c);
    } else {
      out += static_cast<char>(c);
    }
  }
  return out + "\"";
}

// Writes the constants and the tables declared in runtime/tables.h.
class DataWriter {
 public:
  DataWriter(const ir::Module& module, const Target& target) : module_(module), target_(target) {}

  std::string run(const std::vector<MFunction>& functions) {
    bool macos = target_.system == Target::System::MacOS;
    line(macos ? ".section __TEXT,__const" : ".section .rodata");
    bytes("source_text", module_.functions[module_.entry]->source->text);
    bytes("source_name_text", module_.functions[module_.entry]->source->name);
    for (size_t i = 0; i < module_.strings.size(); ++i) {
      bytes(std::format("string_bytes_{}", i), module_.strings[i]);
    }
    for (size_t i = 0; i < functions.size(); ++i) {
      bytes(std::format("name_{}", i), module_.functions[i]->name);
    }
    callSites(functions);

    // Pointers have to be filled in when the program is loaded, so this part cannot
    // be in the read-only section. String constants are here because the collector
    // looks at their mark.
    line(macos ? ".section __DATA,__const" : ".section .data.rel.ro,\"aw\"");
    line(".p2align 3");
    symbol("functions");
    for (size_t i = 0; i < functions.size(); ++i) pointer(std::format("name_{}", i));
    symbol("source_name");
    pointer("source_name_text");
    symbol("source_length");
    line(std::format(".quad {}", module_.functions[module_.entry]->source->text.size()));
    line(".data");
    line(".p2align 3");
    for (size_t i = 0; i < module_.strings.size(); ++i) {
      symbol(std::format("string_{}", i));
      line(".quad 0, 0");
      pointer(std::format("string_bytes_{}", i));
      line(std::format(".quad {}, 0", module_.strings[i].size()));
    }
    return std::move(out_);
  }

 private:
  void line(std::string_view text) { (out_ += "  ") += std::string(text) + "\n"; }

  std::string full(std::string_view name) const {
    return std::format("{}loonie_{}", target_.symbolPrefix(), name);
  }
  void symbol(std::string_view name) {
    line(".globl " + full(name));
    out_ += full(name) + ":\n";
  }
  void pointer(std::string_view name) { line(".quad " + full(name)); }
  void bytes(std::string_view name, std::string_view text) {
    symbol(name);
    line(".asciz " + quoted(text));
  }

  static std::string place(Loc loc) {
    return std::format("{}, {}, {}", loc.line, loc.column, loc.length);
  }

  void callSites(const std::vector<MFunction>& functions) {
    line(".p2align 3");
    std::string inlineSites;
    std::string stackMaps;
    int inlineCount = 0;
    int mapWords = 0;
    int64_t count = 0;
    symbol("call_sites");
    for (const MFunction& function : functions) {
      // Which stack map each position has.
      std::vector<int> mapOf(function.positions.size(), -1);
      for (const MBlock& block : function.blocks) {
        for (const MInstr& instr : block.instrs) {
          if (instr.stackMap >= 0) mapOf[instr.position] = instr.stackMap;
        }
      }
      std::vector<int> mapStart;
      for (const auto& slots : function.stackMaps) {
        mapStart.push_back(mapWords);
        stackMaps += std::format("  .long {}", slots.size());
        for (int slot : slots) stackMaps += std::format(", {}", frameOffset(function, slot));
        stackMaps += "\n";
        mapWords += static_cast<int>(slots.size()) + 1;
      }
      for (size_t i = 0; i < function.positions.size(); ++i) {
        const Position& at = function.positions[i];
        line(std::format(".long {} - {}, {}, {}, {}, {}",
                         siteLabel(function, static_cast<int>(i), target_), full("text"),
                         function.source->index, place(at.loc),
                         at.inlinedAt < 0 ? -1 : inlineCount + at.inlinedAt,
                         mapOf[i] < 0 ? -1 : mapStart[mapOf[i]]));
        ++count;
      }
      for (const ir::InlineSite& site : function.source->inlineSites) {
        inlineSites += std::format("  .long {}, {}, {}\n", site.callee, place(site.call),
                                   site.parent < 0 ? -1 : inlineCount + site.parent);
      }
      inlineCount += static_cast<int>(function.source->inlineSites.size());
    }
    line(".p2align 3");
    symbol("call_site_count");
    line(std::format(".quad {}", count));
    symbol("inline_sites");
    out_ += inlineSites;
    line(".long 0");  // so that an empty table still has an address of its own
    symbol("stack_maps");
    out_ += stackMaps;
    line(".long 0");
  }

  // Where a slot is, counted from the frame pointer.
  int64_t frameOffset(const MFunction& function, int slot) const {
    int saved = std::popcount(function.savedRegisters);
    int64_t bytes = (function.outgoingWords + function.slotCount + saved) * 8;
    return (function.outgoingWords + slot) * 8 - ((bytes + 15) & ~15);
  }

  const ir::Module& module_;
  const Target& target_;
  std::string out_;
};

}  // namespace

std::string siteLabel(const MFunction& function, int position, const Target& target) {
  return std::format("{}site_{}_{}", target.system == Target::System::MacOS ? "L" : ".L",
                     function.source->index, position);
}

Listing generate(const ir::Module& module, const Target& target) {
  Listing listing;
  std::vector<MFunction> functions;
  for (const auto& function : module.functions) {
    MFunction& out = functions.emplace_back(select(*function, target));
    allocateRegisters(out, target);
    listing.functions.push_back({function->name, emitArm64(out, target)});
  }
  std::string prefix = target.symbolPrefix();
  listing.data = std::format("  .globl {0}loonie_text_end\n{0}loonie_text_end:\n"
                             "  .globl {0}loonie_main\n{0}loonie_main:\n  b {0}{1}\n", prefix,
                             symbolOf(*module.functions[module.entry]));
  listing.data += DataWriter(module, target).run(functions);
  if (target.system == Target::System::Linux) {
    listing.data += "  .section .note.GNU-stack,\"\",%progbits\n";
  }
  // The code starts with the label that all offsets in the tables count from.
  listing.functions.front().lines.insert(
      listing.functions.front().lines.begin(),
      {{"  .text", {}}, {"  .p2align 2", {}}, {std::format("  .globl {}loonie_text", prefix), {}},
       {prefix + "loonie_text:", {}}});
  return listing;
}

std::string Listing::text() const {
  std::string out;
  for (const Part& part : functions) {
    for (const ir::Line& line : part.lines) (out += line.text) += '\n';
  }
  return out + data;
}

}  // namespace loonie::native
