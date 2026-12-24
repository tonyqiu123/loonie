#include "bytecode.h"

#include <algorithm>
#include <format>
#include <iterator>
#include <utility>

#include "library.h"

namespace loonie {

std::string_view opName(Op op) {
  constexpr std::string_view names[] = {
#define X(name, operands) #name,
      LOONIE_OPCODES(X)
#undef X
  };
  return names[static_cast<int>(op)];
}

std::string_view opOperands(Op op) {
  constexpr std::string_view operands[] = {
#define X(name, operands) operands,
      LOONIE_OPCODES(X)
#undef X
  };
  return operands[static_cast<int>(op)];
}

void Proto::setReferences(std::vector<Reg> registers) {
  refRegisters = std::move(registers);
  std::ranges::copy_if(refRegisters, std::back_inserter(clearOnEntry),
                       [this](Reg reg) { return reg >= paramCount; });
  closureShape = {static_cast<int64_t>(captures.size()), captureIsRef.data()};
}

Value Program::addString(std::string text) {
  const std::string& kept = texts.emplace_back(std::move(text));
  return Value::ofRef(&strings.emplace_back(StringObject::constant(kept)));
}

Value Program::addEmptyVariant(const Type* layout, int number) {
  StructObject& object =
      emptyVariants.emplace_back(StructObject(layout), Value::ofInt(number)).object;
  object.place = Object::Place::Constant;
  return Value::ofRef(&object);
}

InstrText describe(const Proto& proto, size_t index, const Program& program) {
  Instr in = proto.code[index];
  std::string operands;
  std::string note;
  int small[] = {in.a(), in.b(), in.c()};
  int position = 0;
  for (char kind : opOperands(in.op())) {
    std::string text;
    int value = small[position++];
    switch (kind) {
      case 'w':
      case 'r':
        if (value == kNoReg) continue;
        text = std::format("r{}", value);
        break;
      case 'u': text = std::to_string(value); break;
      case 's': text = std::to_string(static_cast<int8_t>(value)); break;
      case 't':
        text = std::to_string(value);
        note = program.types[value]->name;
        break;
      case 'T':
        text = std::to_string(in.bx());
        note = program.types[in.bx()]->name;
        break;
      case 'K':
        text = std::format("k{}", in.bx());
        note = toString(proto.constants[in.bx()], proto.constantTypes[in.bx()], true);
        break;
      case 'I': text = std::to_string(in.sbx()); break;
      case 'G':
        text = std::format("g{}", in.bx());
        note = program.globals[in.bx()].name;
        break;
      case 'F':
        text = std::format("f{}", in.bx());
        note = program.functions[in.bx()]->name;
        break;
      case 'l':
        text = std::to_string(value);
        note = libraryFunctions()[value].name;
        break;
      case 'L':
      case 'J': text = std::format("-> {}", static_cast<int>(index) + 1 + in.distance()); break;
    }
    operands += (operands.empty() ? "" : ", ") + text;
  }
  return {opName(in.op()), std::move(operands), std::move(note)};
}

std::string disassemble(const Proto& proto, const Program& program) {
  std::string out = std::format("fn {}: {} parameters, {} registers", proto.name, proto.paramCount,
                                proto.registerCount);
  // Where each captured value comes from: a register (r) or a capture (c) of the
  // enclosing function.
  for (size_t i = 0; i < proto.captures.size(); ++i) {
    const Capture& capture = proto.captures[i];
    out += std::format("{}{}{}", i ? ", " : ", captures ", capture.fromRegister ? "r" : "c",
                       capture.index);
  }
  out += "\n";
  int line = 0;
  for (size_t i = 0; i < proto.code.size(); ++i) {
    // The source line, only where it changes.
    bool newLine = proto.locs[i].line != line;
    line = proto.locs[i].line;
    out += newLine ? std::format("{:5} ", line) : std::string(6, ' ');
    auto [name, operands, note] = describe(proto, i, program);
    out += std::format("{:4}  {:<14}", i, name);
    out += note.empty() ? operands : std::format("{:<16}; {}", operands, note);
    while (out.back() == ' ') out.pop_back();
    out += '\n';
  }
  return out;
}

}  // namespace loonie
