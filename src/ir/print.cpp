// The text form of the IR.
#include <bit>
#include <format>

#include "ir/ir.h"
#include "runtime/abi.h"

namespace loonie::ir {
namespace {

std::string constant(const Instr& instr) {
  switch (instr.ty) {
    case Ty::F64: return std::format("{}", std::bit_cast<double>(instr.imm));
    case Ty::Bool: return instr.imm ? "true" : "false";
    case Ty::Ref: return "null";
    default: return std::to_string(instr.imm);
  }
}

std::string escaped(std::string_view text) {
  std::string out = "\"";
  for (char c : text) {
    if (c == '\n') out += "\\n";
    else if (c == '"' || c == '\\') (out += '\\') += c;
    else out += c;
  }
  return out + "\"";
}

// What the instruction has besides operands, such as the callee of a call.
std::string detail(const Function& function, const Instr& instr) {
  switch (instr.op) {
    case Op::Const: return constant(instr);
    case Op::String: return escaped(function.module->strings[instr.imm]);
    case Op::Param:
    case Op::Half: return std::to_string(instr.imm);
    case Op::LocalGet:
    case Op::LocalSet: return "$" + function.locals[instr.imm].name;
    case Op::Call:
    case Op::StaticClosure:
    case Op::NewClosure: return "@" + function.module->functions[instr.imm]->name;
    case Op::NewStruct:
    case Op::EmptyVariant:
    case Op::NewArray: return instr.type->name;
    case Op::FieldGet:
    case Op::FieldSet: {
      const auto& fields = instr.type->fields;
      Ty ty = instr.op == Op::FieldSet ? instr.args[1]->ty : instr.ty;
      std::string first = std::format("{}.{}", instr.type->name, fields[instr.imm].name);
      return ty == Ty::F64x2 ? std::format("{}+{}", first, fields[instr.imm + 1].name) : first;
    }
    case Op::EnumGet: return std::format("{}.{}", instr.type->name, instr.imm - 1);
    case Op::Capture: return std::to_string(instr.imm);
    case Op::CheckGlobal:
    case Op::CheckGlobalSet:
    case Op::GlobalGet:
    case Op::GlobalSet:
    case Op::GlobalInit: return "$" + function.module->globals[instr.imm].name;
    case Op::Runtime:
      return std::string(runtime::info(static_cast<runtime::Fn>(instr.imm)).name);
    default: return "";
  }
}

std::string describe(const Function& function, const Block& block, const Instr& instr) {
  std::string out = "  ";
  if (instr.ty != Ty::Void) out += std::format("%{}: {} = ", instr.id, name(instr.ty));
  out += name(instr.op);
  std::string separator = " ";
  auto add = [&](const std::string& text) {
    if (text.empty()) return;
    out += separator + text;
    separator = ", ";
  };
  add(detail(function, instr));
  for (size_t i = 0; i < instr.args.size(); ++i) {
    std::string arg = std::format("%{}", instr.args[i]->id);
    add(instr.op == Op::Phi ? std::format("b{}: {}", block.preds[i]->id, arg) : arg);
  }
  if (instr.has(kTerminator)) {
    for (const Block* succ : block.succs) add(std::format("b{}", succ->id));
  }
  return out;
}

}  // namespace

std::vector<Line> describe(const Function& function) {
  std::string header = std::format("fn {}(", function.name);
  for (size_t i = 0; i < function.params.size(); ++i) {
    header += std::format("{}{}", i ? ", " : "", name(function.params[i]));
  }
  header += std::format(") -> {} {{", name(function.result));

  std::vector<Line> lines = {{header, function.loc}};
  for (const auto& block : function.blocks) {
    std::string label = std::format("b{}:", block->id);
    if (!block->preds.empty()) {
      label += "  ; from";
      for (const Block* pred : block->preds) label += std::format(" b{}", pred->id);
    }
    lines.push_back({label});
    for (const Instr* instr : block->instrs) {
      lines.push_back({describe(function, *block, *instr), instr->loc});
    }
  }
  lines.push_back({"}"});
  return lines;
}

std::string dump(const Module& module) {
  std::string out;
  for (const auto& function : module.functions) {
    if (!out.empty()) out += "\n";
    for (const Line& line : describe(*function)) out += line.text + "\n";
  }
  return out;
}

}  // namespace loonie::ir
