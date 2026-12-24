#include "native/debug.h"

#include <algorithm>
#include <format>
#include <set>
#include <utility>
#include <vector>

#include "native/debug_types.h"
#include "native/dwarf.h"
#include "native/layout.h"
#include "native/select.h"

namespace loonie::native {
namespace {

// A part of a program without a gap, between two labels.
struct Range {
  std::string from, to;
};

// Loonie has no number of its own there. With the one for C99, debuggers know what a line
// and a call are, and need no more.
constexpr int kLanguage = 0x0c;

std::pair<int, int> place(Loc loc) { return {loc.line, loc.column}; }

class DebugWriter {
 public:
  DebugWriter(Listing& listing, const ir::Module& module, const Target& target)
      : listing_(listing), module_(module), target_(target), out_(target), types_(out_) {}

  void run(const std::string& directory) {
    for (const auto& function : module_.functions) {
      bool isNew = std::ranges::find(files_, function->source->file) == files_.end();
      if (!isNew) continue;
      files_.push_back(function->source->file);
      names_ += std::format("  .file {} {}\n", files_.size(), quoted(function->source->name));
    }
    auto part = listing_.functions.begin();
    for (const auto& function : module_.functions) {
      if (function->isUsed) describe(*function, *part++);
    }
    // Only for debuggers: nothing else needs a way through the frames.
    if (!out_.isMacOS()) names_ += "  .cfi_sections .debug_frame\n";
    listing_.functions.front().lines.insert(listing_.functions.front().lines.begin(),
                                            {names_.substr(0, names_.size() - 1)});
    write(directory);
  }

 private:
  // --- Lines ---

  // Counts from 1, in the order of the .file lines.
  size_t fileNumber(int file) const {
    return std::ranges::find(files_, file) - files_.begin() + 1;
  }

  // Where a debugger finds the caller of a function, if it stops at this point. It could guess
  // that if every function began with making its frame. The numbers are those of the DWARF
  // standard: the frame pointer is register 29 or 6, the stack pointer 31 or 7. The address
  // in question is that of the stack pointer in front of the call.
  std::string whereIsCaller(ir::Frame frame) const {
    bool isArm = target_.arch == Target::Arch::Arm64;
    if (frame == ir::Frame::None) {
      return isArm ? "  .cfi_def_cfa 31, 0\n  .cfi_restore 29\n  .cfi_restore 30"
                   : "  .cfi_def_cfa 7, 8\n  .cfi_restore 6";
    }
    bool isLinked = frame == ir::Frame::Linked;
    return isArm ? std::format("  .cfi_def_cfa {}, 16\n  .cfi_offset 29, -16\n  .cfi_offset 30, -8",
                               isLinked ? 29 : 31)
                 : std::format("  .cfi_def_cfa {}, 16\n  .cfi_offset 6, -16", isLinked ? 6 : 7);
  }

  void describe(const ir::Function& function, Listing::Part& part) {
    // The parts of the code for each inlined call, and behind them those where each variable is
    // visible.
    std::vector<std::vector<Range>> ranges(function.inlineSites.size() + function.locals.size());
    std::vector<int> open;  // those around the current instruction, outermost first
    std::vector<int> variables = findBlocks(function);
    std::vector<ir::Line> lines;
    Loc last = kNoLoc;
    auto locate = [&](Loc loc, std::string_view more) {
      lines.push_back({std::format("  .loc {} {} {}{}", fileNumber(loc.file), loc.line,
                                   loc.column, more)});
      last = loc;
    };
    auto closeTo = [&](size_t depth) {
      if (open.size() == depth) return;
      std::string label = newLabel(lines);
      for (; open.size() > depth; open.pop_back()) ranges[open.back()].back().to = label;
    };
    std::string start;
    ir::Frame frame = ir::Frame::None;
    bool isBody = false;  // behind the part that makes the stack frame
    Loc parameters = kNoLoc;  // the last one
    for (const ir::Instr* instr : function.entry()->instrs) {
      if (instr->op == ir::Op::Param) parameters = instr->loc;
    }
    for (ir::Line& line : part.lines) {
      bool isLabel = !line.text.starts_with(' ');
      if (isLabel && start.empty() && line.text.ends_with(symbolOf(function) + ":")) {
        start = line.text.substr(0, line.text.size() - 1);
        lines.push_back(std::move(line));
        lines.push_back({"  .cfi_startproc"});
        if (function.loc.line > 0) locate(function.loc, "");
        continue;
      }
      if (!isLabel && line.frame != frame && !start.empty()) {
        frame = line.frame;
        lines.push_back({whereIsCaller(frame)});
      }
      if (line.loc.line > 0) {
        std::vector<int> around;
        for (int site = line.inlinedAt; site >= 0; site = function.inlineSites[site].parent) {
          around.push_back(site);
        }
        std::ranges::reverse(around);
        for (int i : variables) {
          if (isVisible(function.locals[i], line.loc)) {
            around.push_back(static_cast<int>(function.inlineSites.size()) + i);
          }
        }
        size_t same = std::ranges::mismatch(open, around).in1 - open.begin();
        closeTo(same);
        if (same < around.size()) {
          std::string label = newLabel(lines);
          for (size_t i = same; i < around.size(); ++i) {
            ranges[around[i]].push_back({label, ""});
          }
          open = std::move(around);
        }
        // A debugger that stops at the function stops there, where the parameters are in place.
        bool startsBody = !isBody && place(parameters) < place(line.loc);
        if (startsBody || line.loc != last) locate(line.loc, startsBody ? " prologue_end" : "");
        isBody |= startsBody;
      }
      lines.push_back(std::move(line));
    }
    closeTo(0);
    std::string end = newLabel(lines);
    lines.push_back({"  .cfi_endproc"});
    part.lines = std::move(lines);

    out_.entry(dwarf::Function);
    out_.text(function.name);
    declaration(function);
    std::string length = out_.distance(start, end);
    out_.line(std::format(".quad {}, {}", start, length));
    out_.expression(dwarf::framePointer(target_));
    for (size_t i = 0; i < function.locals.size(); ++i) {
      if (isEverywhere(function.locals[i])) variable(function, i, part.variables);
    }
    calls(function, ranges, -1);
    ranges.erase(ranges.begin(), ranges.begin() + function.inlineSites.size());
    blocks(function, ranges, variables, part.variables);
    out_.end();
  }

  std::string newLabel(std::vector<ir::Line>& lines) {
    std::string label = out_.local("range", labels_++);
    lines.push_back({label + ":"});
    return label;
  }

  // --- The tree of functions ---

  // The calls that were inlined into `parent`, which is one itself or -1.
  void calls(const ir::Function& function, const std::vector<std::vector<Range>>& ranges,
             int parent) {
    for (size_t i = 0; i < function.inlineSites.size(); ++i) {
      const ir::InlineSite& site = function.inlineSites[i];
      if (site.parent != parent || ranges[i].empty()) continue;
      inlined_.insert(site.callee);
      out_.entry(dwarf::InlinedCall);
      out_.reference(out_.local("inlined", site.callee));
      rangeTable(ranges[i]);
      out_.number(fileNumber(site.call.file));
      out_.number(site.call.line);
      out_.number(site.call.column);
      calls(function, ranges, static_cast<int>(i));
      out_.end();
    }
  }

  // Refers to a new table, which counts from the start of the program.
  void rangeTable(const std::vector<Range>& ranges) {
    std::string table = out_.local("ranges", ++tables_);
    out_.offset(table, out_.local("ranges", 0));
    ranges_ += table + ":\n";
    for (const Range& range : ranges) {
      ranges_ += std::format("  .quad {}, {}\n", out_.distance(begin(), range.from),
                             out_.distance(begin(), range.to));
    }
    ranges_ += "  .quad 0, 0\n";
  }

  void declaration(const ir::Function& function) {
    out_.number(fileNumber(function.source->file));
    out_.number(std::max(function.loc.line, 0));
  }

  // --- Variables ---

  static bool isEverywhere(const ir::Local& local) { return local.type && local.from.line == 0; }
  static bool isVisible(const ir::Local& local, Loc loc) {
    return place(local.from) <= place(loc) && place(loc) <= place(local.to);
  }

  // The variables that are visible in a part of the function only, so that one comes behind all
  // those that are visible wherever it is.
  static std::vector<int> findBlocks(const ir::Function& function) {
    std::vector<int> out;
    for (size_t i = 0; i < function.locals.size(); ++i) {
      const ir::Local& local = function.locals[i];
      if (local.type && !isEverywhere(local)) out.push_back(static_cast<int>(i));
    }
    std::ranges::stable_sort(out, {}, [&](int i) { return place(function.locals[i].from); });
    return out;
  }

  // Each variable has a block of its own, from its declaration to the end of the block that it
  // is in. So a debugger finds the right one of two with the same name. `variables` are in the
  // order of findBlocks().
  void blocks(const ir::Function& function, const std::vector<std::vector<Range>>& ranges,
              const std::vector<int>& variables, int64_t offset) {
    std::vector<int> open;
    for (int i : variables) {
      if (ranges[i].empty()) continue;
      const ir::Local& local = function.locals[i];
      while (!open.empty() && !isVisible(function.locals[open.back()], local.to)) {
        out_.end();
        open.pop_back();
      }
      out_.entry(dwarf::VariableBlock);
      rangeTable(ranges[i]);
      variable(function, i, offset);
      open.push_back(i);
    }
    for (size_t i = 0; i < open.size(); ++i) out_.end();
  }

  // `offset` is the place of the first one in the frame.
  void variable(const ir::Function& function, size_t i, int64_t offset) {
    const ir::Local& local = function.locals[i];
    out_.entry(i < function.params.size() ? dwarf::Parameter : dwarf::Variable);
    out_.text(local.name);
    out_.reference(types_.labelOf(local.type));
    dwarf::Expression steps =
        dwarf::inFrame(offset + layout::kWord * static_cast<int64_t>(i));
    if (local.isInCell) dwarf::follow(steps, layout::kCellValue);
    out_.expression(steps);
  }

  // Those that functions share with the script.
  void globals() {
    for (size_t i = 0; i < module_.globals.size(); ++i) {
      const ir::Global& global = module_.globals[i];
      out_.entry(dwarf::Variable);
      out_.text(global.name);
      out_.reference(types_.labelOf(global.type));
      out_.address(std::string(target_.symbolPrefix()) + "loonie_globals",
                   layout::kGlobalSize * static_cast<int64_t>(i) + layout::kGlobalValue);
    }
  }

  void write(const std::string& directory) {
    globals();
    types_.write();
    std::string entries = out_.take();
    auto section = [&](std::string_view name) {
      out_.line(out_.startOf(name));
      out_.label(out_.local(name, 0));
    };
    section("line");
    section("abbrev");
    std::string kinds = out_.take() + dwarf::kindTable();
    section("info");
    std::string start = out_.local("info_start", 0), end = out_.local("info_end", 0);
    out_.line(std::format(".long {} - {}", end, start));
    out_.label(start);
    out_.line(".short 4");
    out_.offset(out_.local("abbrev", 0), out_.local("abbrev", 0));
    out_.byte(8);
    out_.entry(dwarf::Program);
    out_.text("loonie");
    out_.line(std::format(".short {}", kLanguage));
    out_.text(module_.functions[module_.entry]->source->name);
    out_.text(directory);
    out_.offset(out_.local("line", 0), out_.local("line", 0));
    std::string length = out_.distance(begin(), begin() + "_end");
    out_.line(std::format(".quad {}, {}", begin(), length));
    for (int callee : inlined_) {
      out_.label(out_.local("inlined", callee));
      out_.entry(dwarf::InlinedFunction);
      out_.text(module_.functions[callee]->name);
      declaration(*module_.functions[callee]);
      out_.byte(1);
    }
    std::string info = out_.take() + entries;
    out_.end();
    out_.label(end);
    section("ranges");
    listing_.data += kinds + info + out_.take() + ranges_;
  }

  std::string begin() const { return std::string(target_.symbolPrefix()) + "loonie_text"; }

  Listing& listing_;
  const ir::Module& module_;
  const Target& target_;
  std::vector<int> files_;  // Source::file, in the order of their numbers in DWARF
  std::string names_;
  dwarf::Writer out_;  // the entries
  std::string ranges_;
  TypeWriter types_;
  std::set<int> inlined_;     // functions that have been inlined at least once
  int labels_ = 0;
  int tables_ = 0;
};

}  // namespace

void addDebugInfo(Listing& listing, const ir::Module& module, const Target& target,
                  const std::string& directory) {
  DebugWriter(listing, module, target).run(directory);
}

}  // namespace loonie::native
