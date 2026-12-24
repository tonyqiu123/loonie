#include "bytecode_file.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstdlib>
#include <format>
#include <limits>
#include <unordered_map>

#include "library.h"

namespace loonie {
namespace {

using Kind = Type::Kind;

constexpr std::string_view kHeader = "loonie bytecode 1\n";
constexpr std::string_view kKinds[] = {"error", "parameter", "unknown", "void", "int",
                                       "float", "bool", "char", "string", "array",
                                       "function", "struct", "enum"};
constexpr std::string_view kForms[] = {"index", "nullable", "object"};
constexpr int kNoLayout = -1;

std::string quote(std::string_view text) { return std::format("{}:{}", text.size(), text); }

// See LOONIE_OPCODES.
bool hasTwoBytes(char kind) {
  return std::string_view("KTIGFL").find(kind) != std::string_view::npos;
}

// --- Writing ---

class Writer {
 public:
  explicit Writer(const Program& program) : program_(program) {}

  std::string write(const Proto& script) {
    out_ = kHeader;
    sources();
    // Instructions refer to the types of the program by number, so those come first.
    for (const Type* type : program_.types) numberOf(type);
    std::string functions;
    std::swap(out_, functions);
    size_t scriptNumber = 0;
    for (size_t i = 0; i < program_.functions.size(); ++i) {
      if (program_.functions[i].get() == &script) scriptNumber = i;
      function(*program_.functions[i]);
    }
    std::swap(out_, functions);
    types();
    line("globals {}", program_.globals.size());
    for (const GlobalInfo& global : program_.globals) {
      line("{} {:d}", quote(global.name), global.isRef);
    }
    line("library {}", library_.size());
    for (int number : library_) line("{}", quote(libraryFunctions()[number].name));
    line("functions {} {}", program_.functions.size(), scriptNumber);
    return out_ + functions;
  }

 private:
  template <typename... Args>
  void line(std::format_string<Args...> format, Args&&... args) {
    std::format_to(std::back_inserter(out_), format, std::forward<Args>(args)...);
    out_ += '\n';
  }

  int numberOf(const Type* type) {
    auto [found, isNew] = numbers_.try_emplace(type, static_cast<int>(types_.size()));
    if (isNew) types_.push_back(type);
    return found->second;
  }

  void sources() {
    std::string texts;
    int count = 0;
    for (const auto& source : program_.sources) {
      texts += quote(source->name) + " " + quote(source->text) + "\n";
      ++count;
    }
    line("sources {}", count);
    out_ += texts;
  }

  // The list grows while it is written, because types refer to others.
  void types() {
    std::string texts;
    for (size_t i = 0; i < types_.size(); ++i) texts += describe(*types_[i]) + "\n";
    line("types {}", types_.size());
    out_ += texts;
  }

  std::string describe(const Type& type) {
    std::string text(kKinds[static_cast<int>(type.kind)]);
    if (type.is(Kind::Array)) text += std::format(" {}", numberOf(type.element));
    if (type.is(Kind::Function)) text += " " + quote(type.name);
    if (type.is(Kind::Struct)) {
      text += std::format(" {} {}", quote(type.name), type.fields.size());
      for (const FieldInfo& field : type.fields) {
        text += std::format(" {} {}", quote(field.name), numberOf(field.type));
      }
    }
    if (type.is(Kind::Enum)) {
      text += std::format(" {} {} {}", quote(type.name), kForms[static_cast<int>(type.form)],
                          type.variants.size());
      for (const Variant& variant : type.variants) {
        int layout = variant.layout ? numberOf(variant.layout) : kNoLayout;
        text += std::format(" {} {} {}", quote(variant.name), layout, variant.payload.size());
        for (const Type* part : variant.payload) text += std::format(" {}", numberOf(part));
      }
    }
    return text;
  }

  void function(const Proto& proto) {
    line("fn {} {} {}", quote(proto.name), proto.paramCount, proto.registerCount);
    std::string captures;
    for (size_t i = 0; i < proto.captures.size(); ++i) {
      const Capture& capture = proto.captures[i];
      captures += std::format(" {} {} {}", capture.fromRegister ? "register" : "capture",
                              capture.index, proto.captureIsRef[i]);
    }
    line("captures {}{}", proto.captures.size(), captures);
    std::string refs;
    for (Reg reg : proto.refRegisters) refs += std::format(" {}", reg);
    line("references {}{}", proto.refRegisters.size(), refs);
    line("constants {}", proto.constants.size());
    for (size_t i = 0; i < proto.constants.size(); ++i) {
      constant(proto.constants[i], *proto.constantTypes[i]);
    }
    line("code {}", proto.code.size());
    Loc place = kNoLoc;
    for (size_t i = 0; i < proto.code.size(); ++i) {
      if (const Loc& loc = proto.locs[i]; loc != place) {
        line("at {} {} {} {}", loc.line, loc.column, loc.length, loc.file);
        place = loc;
      }
      auto [a, b, c] = operands(proto.code[i]);
      line("{} {} {} {}", opName(proto.code[i].op()), a, b, c);
    }
  }

  void constant(Value value, const Type& type) {
    if (type.is(Kind::Float)) return line("float {}", floatToString(value.asFloat()));
    if (type.is(Kind::String)) return line("string {}", quote(value.as<StringObject>()->view()));
    if (type.is(Kind::Enum)) {
      auto* object = value.as<StructObject>();
      return line("empty {} {}", numberOf(object->type), object->fields()[0].asInt());
    }
    line("int {}", value.asInt());
  }

  std::array<int, 3> operands(Instr instr) {
    std::array<int, 3> result = {};
    int small[] = {instr.a(), instr.b(), instr.c()};
    size_t position = 0;
    for (char kind : opOperands(instr.op())) {
      int& number = result[position];
      number = small[position++];
      if (kind == 's') number = instr.sc();
      if (kind == 'l') number = libraryPlace(number);
      if (hasTwoBytes(kind)) number = instr.bx();
      if (kind == 'I') number = instr.sbx();
      if (kind == 'J' || kind == 'L') number = instr.distance();
    }
    return result;
  }

  // The file lists the functions it uses by name, so it still works when others are added.
  int libraryPlace(int number) {
    auto found = std::ranges::find(library_, number);
    if (found == library_.end()) found = library_.insert(found, number);
    return static_cast<int>(found - library_.begin());
  }

  const Program& program_;
  std::string out_;
  std::vector<int> library_;
  std::vector<const Type*> types_;
  std::unordered_map<const Type*, int> numbers_;
};

// --- Reading ---

class Reader {
 public:
  explicit Reader(std::string_view text) : rest_(text) {}

  LoadedProgram read() {
    if (!rest_.starts_with(kHeader)) throw BadBytecode("this is not a file with loonie bytecode");
    rest_.remove_prefix(kHeader.size());
    int sources = sectionOf("sources");
    for (int i = 0; i < sources; ++i) {
      std::string name = text();
      program().sources.add(std::move(name), text());
    }
    types();
    int globals = sectionOf("globals");
    for (int i = 0; i < globals; ++i) {
      std::string name = text();
      program().globals.push_back({std::move(name), number(0, 1) == 1});
    }
    for (int left = sectionOf("library"); left > 0; --left) {
      library_.push_back(libraryNumber(text()));
      if (library_.back() < 0) throw BadBytecode("this file is for another version of loonie");
    }
    int functions = sectionOf("functions");
    int script = below(functions);
    for (int i = 0; i < functions; ++i) {
      program().functions.push_back(std::make_unique<Proto>());
    }
    for (const auto& proto : program().functions) function(*proto, sources);
    if (!rest_.empty()) fail();
    result_.script = program().functions[script].get();
    return std::move(result_);
  }

 private:
  Program& program() { return result_.program; }

  [[noreturn]] static void fail() { throw BadBytecode("this file with bytecode is damaged"); }

  std::string_view word() {
    size_t end = rest_.find_first_of(" \n");
    if (end == std::string_view::npos) fail();
    std::string_view result = rest_.substr(0, end);
    rest_.remove_prefix(end + 1);
    return result;
  }

  int64_t number(int64_t least, int64_t most) {
    std::string_view digits = word();
    int64_t value = 0;
    auto [end, error] = std::from_chars(digits.data(), digits.data() + digits.size(), value);
    if (error != std::errc() || end != digits.data() + digits.size()) fail();
    if (value < least || value > most) fail();
    return value;
  }
  int count() { return static_cast<int>(number(0, std::numeric_limits<int>::max() - 1)); }
  int below(size_t limit) { return static_cast<int>(number(0, static_cast<int64_t>(limit) - 1)); }

  std::string text() {
    size_t colon = rest_.find(':');
    size_t size = 0;
    auto [end, error] = std::from_chars(rest_.data(), rest_.data() + rest_.size(), size);
    if (error != std::errc() || end != rest_.data() + colon) fail();
    rest_.remove_prefix(colon + 1);
    if (rest_.size() <= size) fail();
    std::string result(rest_.substr(0, size));
    rest_.remove_prefix(size + 1);
    return result;
  }

  void expect(std::string_view wanted) {
    if (word() != wanted) fail();
  }
  // "types 5" starts a list of 5 types. Each of them takes some of the text that is left, so
  // a damaged number cannot ask for more memory than that.
  int sectionOf(std::string_view name) {
    expect(name);
    return below(std::min<size_t>(rest_.size(), std::numeric_limits<int>::max()));
  }

  // The place of the next word in a list of words.
  template <typename Names>
  int oneOf(const Names& names) {
    std::string_view name = word();
    for (size_t i = 0; i < std::size(names); ++i) {
      if (names[i] == name) return static_cast<int>(i);
    }
    fail();
  }

  // --- Types ---

  const Type* type() { return result_.types[below(result_.types.size())].get(); }

  void types() {
    int count = sectionOf("types");
    for (int i = 0; i < count; ++i) result_.types.push_back(std::make_unique<Type>());
    for (const auto& type : result_.types) fill(*type);
    // Whether an enum is a reference depends on its form, so this waits for all of them.
    for (const auto& type : result_.types) {
      type->findRefFields();
      program().types.push_back(type.get());
    }
  }

  void fill(Type& result) {
    result.kind = static_cast<Kind>(oneOf(kKinds));
    result.name = kKinds[static_cast<int>(result.kind)];
    if (result.is(Kind::Array)) result.element = type();
    if (result.kind < Kind::Function) return;
    result.name = text();
    if (result.is(Kind::Struct)) {
      for (int left = below(256); left > 0; --left) {
        std::string name = text();
        result.fields.push_back({std::move(name), type()});
      }
    } else if (result.is(Kind::Enum)) {
      result.form = static_cast<EnumForm>(oneOf(kForms));
      for (int left = count(); left > 0; --left) {
        Variant variant{.name = text()};
        int64_t layout = number(kNoLayout, static_cast<int64_t>(result_.types.size()) - 1);
        if (layout != kNoLayout) variant.layout = result_.types[layout].get();
        for (int parts = below(256); parts > 0; --parts) variant.payload.push_back(type());
        result.variants.push_back(std::move(variant));
      }
    }
  }

  // --- Functions ---

  void function(Proto& proto, int sources) {
    expect("fn");
    proto.name = text();
    proto.paramCount = below(256);
    proto.registerCount = below(256);
    int captures = sectionOf("captures");
    proto.captures.resize(captures);
    proto.captureIsRef.resize(captures);
    for (int i = 0; i < captures; ++i) {
      constexpr std::string_view places[] = {"capture", "register"};
      proto.captures[i].fromRegister = oneOf(places) == 1;
      proto.captures[i].index = static_cast<uint8_t>(below(256));
      proto.captureIsRef[i] = static_cast<uint8_t>(number(0, 1));
    }
    std::vector<Reg> references(sectionOf("references"));
    for (Reg& reg : references) reg = static_cast<Reg>(below(proto.registerCount));
    proto.setReferences(std::move(references));
    for (int left = sectionOf("constants"); left > 0; --left) {
      proto.constants.push_back(constant());
    }
    int size = sectionOf("code");
    Loc place = kNoLoc;
    while (static_cast<int>(proto.code.size()) < size) {
      std::string_view name = word();
      if (name == "at") {
        place = {count(), count(), count(), below(sources)};
        continue;
      }
      proto.code.push_back(instruction(name, proto, size));
      proto.locs.push_back(place);
    }
    if (proto.code.empty() || !endsFunction(proto.code.back().op())) fail();
  }

  Value constant() {
    constexpr std::string_view kinds[] = {"int", "float", "string", "empty"};
    switch (oneOf(kinds)) {
      case 0:
        return Value::ofInt(number(std::numeric_limits<int64_t>::min(),
                                   std::numeric_limits<int64_t>::max()));
      case 1: return Value::ofFloat(std::strtod(std::string(word()).c_str(), nullptr));
      case 2: return program().addString(text());
      default: {
        const Type* layout = type();
        return program().addEmptyVariant(layout, count());
      }
    }
  }

  static bool endsFunction(Op op) {
    return op == Op::RETURN || op == Op::RETURN_VOID || op == Op::JUMP;
  }

  Instr instruction(std::string_view name, const Proto& proto, int size) {
    static const std::unordered_map<std::string_view, Op> ops = [] {
      std::unordered_map<std::string_view, Op> result;
      for (int i = 0; i <= static_cast<int>(Op::CLOCK); ++i) {
        result[opName(static_cast<Op>(i))] = static_cast<Op>(i);
      }
      return result;
    }();
    auto found = ops.find(name);
    if (found == ops.end()) fail();
    Op op = found->second;
    std::string_view kinds = opOperands(op);
    int next = static_cast<int>(proto.code.size()) + 1;  // where jumps count from
    int numbers[3] = {};
    bool isWide = false;
    for (size_t i = 0; i < 3; ++i) {
      char kind = i < kinds.size() ? kinds[i] : '0';
      numbers[i] = operand(kind, op, proto, next, size);
      isWide |= hasTwoBytes(kind);
    }
    if (op == Op::JUMP) return Instr::jump(numbers[0]);
    return isWide ? Instr::abx(op, numbers[0], numbers[1])
                  : Instr::abc(op, numbers[0], numbers[1], numbers[2]);
  }

  int operand(char kind, Op op, const Proto& proto, int next, int size) {
    switch (kind) {
      case 'w':
      case 'r': {
        int reg = below(256);
        if (reg >= proto.registerCount && !(op == Op::ARGS && reg == kNoReg)) fail();
        return reg;
      }
      case 'u': return below(256);
      case 's': return static_cast<int>(number(-128, 127));
      case 't': return below(std::min<size_t>(result_.types.size(), 256));
      case 'T': return below(result_.types.size());
      case 'K': return below(proto.constants.size());
      case 'I': return static_cast<int>(number(-32768, 32767));
      case 'G': return below(program().globals.size());
      case 'F': return below(program().functions.size());
      case 'l': return library_[below(library_.size())];
      case 'L':
      case 'J': return static_cast<int>(number(-next, size - 1 - next));
      default: return below(1);
    }
  }

  std::string_view rest_;
  std::vector<int> library_;  // the numbers in this version
  LoadedProgram result_;
};

}  // namespace

std::string writeBytecode(const Program& program, const Proto& script) {
  return Writer(program).write(script);
}

LoadedProgram readBytecode(std::string_view text) { return Reader(text).read(); }

}  // namespace loonie
