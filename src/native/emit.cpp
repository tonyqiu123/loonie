#include "native/emit.h"

#include <algorithm>
#include <format>
#include <set>

#include "native/layout.h"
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
    for (const auto& function : module_.functions) {
      if (sourceNumber(*function) == sources_.size()) sources_.push_back(function->source.get());
    }
    for (size_t i = 0; i < sources_.size(); ++i) {
      bytes(std::format("source_name_{}", i), sources_[i]->name);
      bytes(std::format("source_text_{}", i), sources_[i]->text);
    }
    for (size_t i = 0; i < module_.strings.size(); ++i) {
      bytes(std::format("string_bytes_{}", i), module_.strings[i]);
    }
    for (size_t i = 0; i < module_.functions.size(); ++i) {
      bytes(std::format("name_{}", i), module_.functions[i]->name);
    }
    for (size_t i = 0; i < module_.types.size(); ++i) {
      bytes(std::format("type_name_{}", i), module_.types[i]->name);
      for (size_t f = 0; f < module_.types[i]->fields.size(); ++f) {
        bytes(std::format("field_name_{}_{}", i, f), module_.types[i]->fields[f].name);
      }
      for (size_t v = 0; v < module_.types[i]->variants.size(); ++v) {
        bytes(std::format("variant_name_{}_{}", i, v), module_.types[i]->variants[v].name);
      }
    }
    for (size_t i = 0; i < module_.globals.size(); ++i) {
      bytes(std::format("global_name_{}", i), module_.globals[i].name);
    }
    callSites(functions);

    // Pointers have to be filled in when the program is loaded, so this part cannot
    // be in the read-only section.
    line(macos ? ".section __DATA,__const" : ".section .data.rel.ro,\"aw\"");
    line(".p2align 3");
    symbol("functions");
    for (size_t i = 0; i < module_.functions.size(); ++i) {
      pointer(std::format("name_{}", i));
      word(sourceNumber(*module_.functions[i]));
    }
    symbol("sources");
    for (size_t i = 0; i < sources_.size(); ++i) {
      pointer(std::format("source_name_{}", i));
      pointer(std::format("source_text_{}", i));
      word(sources_[i]->text.size());
    }
    types();
    emptyVariants();
    closures();
    globals();

    line(".data");
    line(".p2align 3");
    strings();
    symbol("type_pointers");
    line(std::format(".space {}", (module_.types.size() + 1) * layout::kWord));
    symbol("globals");
    line(std::format(".space {}", (module_.globals.size() + 1) * layout::kGlobalSize));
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

  void word(size_t value) { line(std::format(".quad {}", value)); }

  void number(std::string_view name, size_t value) {
    symbol(name);
    word(value);
  }

  size_t sourceNumber(const ir::Function& function) const {
    return std::ranges::find(sources_, function.source.get()) - sources_.begin();
  }

  // String constants are complete objects, so using one costs nothing.
  void strings() {
    for (size_t i = 0; i < module_.strings.size(); ++i) {
      symbol(std::format("string_{}", i));
      line(std::format(".quad {}", layout::kStringHeader | layout::kConstant));
      pointer(std::format("string_bytes_{}", i));
      line(std::format(".quad {}, 0", module_.strings[i].size()));
    }
  }

  void types() {
    auto indexOf = [&](const Type* type) {
      return std::ranges::find(module_.types, type) - module_.types.begin();
    };
    symbol("types");
    size_t fields = 0, variants = 0;
    for (size_t i = 0; i < module_.types.size(); ++i) {
      const Type& type = *module_.types[i];
      size_t& first = type.is(Type::Kind::Enum) ? variants : fields;
      size_t count = type.is(Type::Kind::Enum) ? type.variants.size() : type.fields.size();
      pointer(std::format("type_name_{}", i));
      line(std::format(".long {}, {}, {}, {}, {}, 0", static_cast<int>(type.kind),
                       type.element ? indexOf(type.element) : -1, static_cast<int>(type.form),
                       first, count));
      first += count;
    }
    number("type_count", module_.types.size());

    // The payloads of the variants come after the fields of all structs.
    symbol("type_variants");
    for (size_t i = 0; i < module_.types.size(); ++i) {
      for (size_t v = 0; v < module_.types[i]->variants.size(); ++v) {
        size_t count = module_.types[i]->variants[v].payload.size();
        pointer(std::format("variant_name_{}_{}", i, v));
        line(std::format(".long {}, {}", fields, count));
        fields += count;
      }
    }
    symbol("type_fields");
    for (size_t i = 0; i < module_.types.size(); ++i) {
      for (size_t f = 0; f < module_.types[i]->fields.size(); ++f) {
        pointer(std::format("field_name_{}_{}", i, f));
        line(std::format(".quad {}", indexOf(module_.types[i]->fields[f].type)));
      }
    }
    for (const Type* type : module_.types) {
      for (const Variant& variant : type->variants) {
        for (const Type* part : variant.payload) line(std::format(".quad 0, {}", indexOf(part)));
      }
    }
    line(".quad 0");
  }

  // Only the number of an empty variant is ever read, so it can do without its type.
  void emptyVariants() {
    for (size_t i = 0; i < module_.emptyVariants.size(); ++i) {
      symbol(std::format("empty_variant_{}", i));
      line(std::format(".quad {}, 0, {}", layout::kStructHeader | layout::kConstant,
                       module_.emptyVariants[i]));
    }
  }

  // A function that captures nothing needs only one closure object, which is a constant.
  // The others need a shape, which tells the collector what their closures contain.
  void closures() {
    std::set<int64_t> constants, shapes;
    for (const auto& function : module_.functions) {
      if (!function->isUsed) continue;
      for (const auto& block : function->blocks) {
        for (const ir::Instr* instr : block->instrs) {
          if (instr->op == ir::Op::StaticClosure) constants.insert(instr->imm);
          if (instr->op == ir::Op::NewClosure) shapes.insert(instr->imm);
        }
      }
    }
    for (int64_t i : constants) {
      symbol(std::format("closure_{}", i));
      line(std::format(".quad {}", layout::kClosureHeader | layout::kConstant));
      line(std::format(".quad {}{}", target_.symbolPrefix(), symbolOf(*module_.functions[i])));
      line(".quad 0");
    }
    for (int64_t i : shapes) {
      const std::vector<bool>& isRef = module_.functions[i]->captureIsRef;
      symbol(std::format("shape_{}", i));
      line(std::format(".quad {}", isRef.size()));
      pointer(std::format("shape_refs_{}", i));
      symbol(std::format("shape_refs_{}", i));
      for (bool ref : isRef) line(std::format(".byte {}", ref ? 1 : 0));
      line(".p2align 3");
    }
    line(".quad 0");
  }

  void globals() {
    symbol("global_records");
    for (size_t i = 0; i < module_.globals.size(); ++i) {
      pointer(std::format("global_name_{}", i));
      line(std::format(".quad {}", module_.globals[i].isRef ? 1 : 0));
    }
    number("global_count", module_.globals.size());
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
    number("call_site_count", count);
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
  std::vector<const Source*> sources_;  // the files that the functions come from
  std::string out_;
};

}  // namespace

// Calls a function of the runtime and keeps every register but the one for the result, which
// normal functions do not. For the compiler this is a function like any other, only that it
// saves far more registers than it would have to.
static MFunction makeStub(runtime::Fn fn, const ir::Function& source, const Target& target) {
  MFunction stub{.source = &source, .symbol = info(fn).stub(), .blocks = std::vector<MBlock>(1)};
  stub.savedRegisters = target.callerSaved & ~maskOf(target.intResult);
  std::vector<MInstr>& instrs = stub.blocks[0].instrs;
  // Its arguments come in scratch registers, so whoever needs an object can have a value in
  // every other one.
  if (fn == runtime::Fn::Allocate) {
    for (int i : {0, 1}) {
      instrs.push_back({.op = MOp::Move, .def = target.intArgs[i], .a = target.scratch[i]});
    }
  }
  instrs.push_back({.op = MOp::Call, .symbol = std::string(info(fn).symbol)});
  instrs.push_back({.op = MOp::Return});
  return stub;
}

static std::vector<ir::Line> emit(const MFunction& function, const Target& target) {
  return target.arch == Target::Arch::X64 ? emitX64(function, target)
                                          : emitArm64(function, target);
}

// The stubs that the functions call.
static std::string stubs(const std::vector<MFunction>& functions, const Target& target) {
  std::set<std::string> called;
  for (const MFunction& function : functions) {
    for (const MBlock& block : function.blocks) {
      for (const MInstr& instr : block.instrs) {
        if (instr.op == MOp::Call) called.insert(instr.symbol);
        if (instr.op == MOp::Allocate) called.insert(info(runtime::Fn::Allocate).stub());
      }
    }
  }
  std::string out;
  for (int i = 0; i < runtime::kFnCount; ++i) {
    auto fn = static_cast<runtime::Fn>(i);
    if (!called.contains(info(fn).stub())) continue;
    ir::Function source;  // labels contain its number, so it must be no other function's
    source.index = functions.front().source->module->functions.size() + i;
    for (const ir::Line& line : emit(makeStub(fn, source, target), target)) {
      out += line.text + "\n";
    }
  }
  return out;
}

std::string siteLabel(const MFunction& function, int position, const Target& target) {
  return std::format("{}site_{}_{}", target.system == Target::System::MacOS ? "L" : ".L",
                     function.source->index, position);
}

Listing generate(const ir::Module& module, const Target& target) {
  Listing listing;
  std::vector<MFunction> functions;
  for (const auto& function : module.functions) {
    // Its name can still be needed, for calls that have been inlined.
    if (!function->isUsed) continue;
    MFunction& out = functions.emplace_back(select(*function, target));
    allocateRegisters(out, target);
    listing.functions.push_back({function->name, emit(out, target)});
  }
  std::string prefix = target.symbolPrefix();
  listing.data = stubs(functions, target);
  listing.data += std::format("  .globl {0}loonie_text_end\n{0}loonie_text_end:\n"
                             "  .globl {0}loonie_main\n{0}loonie_main:\n  {2} {0}{1}\n", prefix,
                             symbolOf(*module.functions[module.entry]),
                             target.arch == Target::Arch::X64 ? "jmp" : "b");
  listing.data += DataWriter(module, target).run(functions);
  if (target.system == Target::System::Linux) {
    listing.data += "  .section .note.GNU-stack,\"\",%progbits\n";
  }
  // The code starts with the label that all offsets in the tables count from.
  std::vector<ir::Line> start = {{"  .text"},
                                 {"  .p2align 4"},
                                 {std::format("  .globl {}loonie_text", prefix)},
                                 {prefix + "loonie_text:"}};
  if (target.arch == Target::Arch::X64) {
    start.insert(start.begin(), {"  .intel_syntax noprefix"});
  }
  auto& first = listing.functions.front().lines;
  first.insert(first.begin(), start.begin(), start.end());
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
