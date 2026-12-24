#include "vm.h"

#include <chrono>
#include <cmath>
#include <format>

#include "diagnostics.h"

namespace loonie {

std::string RuntimeError::format() const {
  std::string out = formatSnippet(std::format("runtime error: {}", what()), *trace[0].source,
                                  trace[0].loc);
  out += "stack trace, most recent call first:\n";
  constexpr size_t kEnds = 8;  // show this many from each end of a long trace
  for (size_t i = 0; i < trace.size(); ++i) {
    if (i == kEnds && trace.size() > 2 * kEnds) {
      size_t hidden = trace.size() - 2 * kEnds;
      out += std::format("  ... {} more calls ...\n", hidden);
      i += hidden;
    }
    const Entry& entry = trace[i];
    out += std::format("  at {} ({}:{}:{})\n", entry.function, entry.source->name, entry.loc.line,
                       entry.loc.column);
  }
  return out;
}

VM::VM(const Program& program, std::ostream& out, Heap::Options heapOptions)
    : program_(program),
      out_(out),
      stack_(std::make_unique<Value[]>(kStackSize)),
      frames_(kMaxFrames),
      heap_([this] { markRoots(); }, heapOptions) {}

void VM::run(const Proto& script) {
  globals_.resize(program_.globals.size());
  for (Reg reg : script.refRegisters) stack_[reg] = Value();
  frames_[0] = {&script, nullptr, script.code.data(), stack_.get(), 0};
  frameCount_ = 1;
  try {
    execute();
  } catch (const std::runtime_error& error) {
    auto trace = stackTrace();
    frameCount_ = 0;
    throw RuntimeError(error.what(), std::move(trace));
  }
}

std::vector<RuntimeError::Entry> VM::stackTrace() const {
  std::vector<RuntimeError::Entry> trace;
  for (size_t i = frameCount_; i-- > 0;) {
    const Frame& frame = frames_[i];
    // pc is already past the instruction that failed or made the call.
    size_t index = frame.pc - frame.proto->code.data() - 1;
    trace.push_back({frame.proto->name, frame.proto->source, frame.proto->locs[index]});
  }
  return trace;
}

// The roots are: the reference registers of every active call, the closures
// those calls run, and the global variables that hold references. A running
// closure is also in a register of its caller today, so marking it here is a
// safeguard that does not rely on how the compiler assigns registers.
void VM::markRoots() {
  for (size_t i = 0; i < frameCount_; ++i) {
    const Frame& frame = frames_[i];
    for (Reg reg : frame.proto->refRegisters) heap_.mark(frame.registers[reg].asRef());
    heap_.mark(frame.closure);
  }
  for (size_t i = 0; i < globals_.size(); ++i) {
    if (program_.globals[i].isRef) heap_.mark(globals_[i].value.asRef());
  }
}

namespace {

// Copies the arguments named by the ARGS words at `pc` to `to`. Returns the
// instruction after them.
inline const Instr* copyArgs(const Instr* pc, size_t count, const Value* from, Value* to) {
  for (size_t i = 0; i < count; i += 3, ++pc) {
    to[i] = from[pc->a()];
    if (i + 1 < count) to[i + 1] = from[pc->b()];
    if (i + 2 < count) to[i + 2] = from[pc->c()];
  }
  return pc;
}

std::string indexMessage(int64_t index, size_t length, std::string_view what) {
  return std::format("index {} is out of range for {} of length {}", index, what, length);
}

std::string rangeMessage(int64_t from, int64_t to, size_t length, std::string_view what) {
  return std::format("the slice {}..{} is out of range for {} of length {}", from, to, what,
                     length);
}

double secondsNow() {
  auto now = std::chrono::steady_clock::now().time_since_epoch();
  return std::chrono::duration<double>(now).count();
}

}  // namespace

// Each instruction ends by jumping straight to the code of the next one, through
// a table of label addresses ("computed goto"). That gives the CPU's branch
// predictor one indirect jump per opcode to learn from. In a plain switch all of
// them can share a single jump. Labels as values are a GCC and Clang extension,
// so a switch does the same job elsewhere, or with -DLOONIE_SWITCH_DISPATCH.
#if (defined(__GNUC__) || defined(__clang__)) && !defined(LOONIE_SWITCH_DISPATCH)
#define LOONIE_COMPUTED_GOTO 1
#endif

#ifdef LOONIE_COMPUTED_GOTO
#pragma GCC diagnostic ignored "-Wpedantic"
#define OP(name) label_##name
#define NEXT             \
  do {                   \
    in = *pc++;          \
    goto* labels[static_cast<int>(in.op())]; \
  } while (0)
#else
#define OP(name) case Op::name
#define NEXT goto next
#endif

// Registers named by the current instruction.
#define A r[in.a()]
#define B r[in.b()]
#define C r[in.c()]

// Must come before anything that can fail or collect: stack traces need it.
#define SAVE_PC() frame->pc = pc
#define FAIL(message)                    \
  do {                                   \
    SAVE_PC();                           \
    throw std::runtime_error(message);   \
  } while (0)

// For the instructions that decide whether the JUMP in the next word runs.
#define JUMP_WHEN(condition)               \
  do {                                     \
    if (condition) pc += pc->distance();   \
    ++pc;                                  \
    NEXT;                                  \
  } while (0)

void VM::execute() {
  Frame* frame = &frames_[0];
  const Instr* pc = frame->pc;      // the next instruction
  Value* r = frame->registers;
  const Value* const stackEnd = stack_.get() + kStackSize;
  Instr in = *pc;                   // the current instruction
  const Proto* callee = nullptr;    // used by the call instructions
  ClosureObject* calleeClosure = nullptr;

#ifdef LOONIE_COMPUTED_GOTO
  static const void* const labels[] = {
#define X(name, operands) &&label_##name,
      LOONIE_OPCODES(X)
#undef X
  };
  NEXT;
#else
next:
  in = *pc++;
  switch (in.op()) {
#endif

  OP(LOAD_CONST) : A = frame->proto->constants[in.bx()]; NEXT;
  OP(LOAD_INT) : A = Value::ofInt(in.sbx()); NEXT;
  OP(MOVE) : A = B; NEXT;

  OP(GET_GLOBAL) : {
    const Global& global = globals_[in.bx()];
    if (!global.initialized) [[unlikely]] {
      FAIL(std::format("'{}' is used before its let statement has run",
                       program_.globals[in.bx()].name));
    }
    A = global.value;
    NEXT;
  }
  OP(SET_GLOBAL) : {
    Global& global = globals_[in.bx()];
    if (!global.initialized) [[unlikely]] {
      FAIL(std::format("'{}' is assigned before its let statement has run",
                       program_.globals[in.bx()].name));
    }
    global.value = A;
    NEXT;
  }
  OP(INIT_GLOBAL) : globals_[in.bx()] = {A, true}; NEXT;

  OP(GET_CAPTURE) : A = frame->closure->captures()[in.b()]; NEXT;
  OP(NEW_CELL) : SAVE_PC(); A = Value::ofRef(heap_.newCell(B, in.c())); NEXT;
  OP(GET_CELL) : A = B.as<CellObject>()->value; NEXT;
  OP(SET_CELL) : A.as<CellObject>()->value = B; NEXT;

  OP(ADD_I) : A = Value::ofInt(wrapAdd(B.asInt(), C.asInt())); NEXT;
  OP(ADD_INT) : A = Value::ofInt(wrapAdd(B.asInt(), in.sc())); NEXT;
  OP(SUB_I) : A = Value::ofInt(wrapSub(B.asInt(), C.asInt())); NEXT;
  OP(MUL_I) : A = Value::ofInt(wrapMul(B.asInt(), C.asInt())); NEXT;
  OP(DIV_I) : {
    if (C.asInt() == 0) [[unlikely]] FAIL("division by zero");
    A = Value::ofInt(wrapDiv(B.asInt(), C.asInt()));
    NEXT;
  }
  OP(MOD_I) : {
    if (C.asInt() == 0) [[unlikely]] FAIL("division by zero");
    A = Value::ofInt(wrapMod(B.asInt(), C.asInt()));
    NEXT;
  }
  OP(NEG_I) : A = Value::ofInt(wrapSub(0, B.asInt())); NEXT;
  OP(AND_I) : A = Value::ofInt(B.asInt() & C.asInt()); NEXT;
  OP(OR_I) : A = Value::ofInt(B.asInt() | C.asInt()); NEXT;
  OP(XOR_I) : A = Value::ofInt(B.asInt() ^ C.asInt()); NEXT;
  OP(SHL_I) : A = Value::ofInt(shiftLeft(B.asInt(), C.asInt())); NEXT;
  OP(SHR_I) : A = Value::ofInt(shiftRight(B.asInt(), C.asInt())); NEXT;
  OP(USHR_I) : A = Value::ofInt(shiftRightZero(B.asInt(), C.asInt())); NEXT;
  OP(ADD_F) : A = Value::ofFloat(B.asFloat() + C.asFloat()); NEXT;
  OP(SUB_F) : A = Value::ofFloat(B.asFloat() - C.asFloat()); NEXT;
  OP(MUL_F) : A = Value::ofFloat(B.asFloat() * C.asFloat()); NEXT;
  OP(DIV_F) : A = Value::ofFloat(B.asFloat() / C.asFloat()); NEXT;
  OP(NEG_F) : A = Value::ofFloat(-B.asFloat()); NEXT;

  OP(LT_I) : A = Value::ofBool(B.asInt() < C.asInt()); NEXT;
  OP(LE_I) : A = Value::ofBool(B.asInt() <= C.asInt()); NEXT;
  OP(EQ_I) : A = Value::ofBool(B.bits() == C.bits()); NEXT;
  OP(LT_F) : A = Value::ofBool(B.asFloat() < C.asFloat()); NEXT;
  OP(LE_F) : A = Value::ofBool(B.asFloat() <= C.asFloat()); NEXT;
  OP(EQ_F) : A = Value::ofBool(B.asFloat() == C.asFloat()); NEXT;
  OP(EQ_S) : A = Value::ofBool(B.as<StringObject>()->view() == C.as<StringObject>()->view()); NEXT;
  OP(NOT) : A = Value::ofBool(!B.asBool()); NEXT;

  OP(INT_TO_FLOAT) : A = Value::ofFloat(static_cast<double>(B.asInt())); NEXT;
  OP(FLOAT_TO_INT) : {
    double value = B.asFloat();
    // Converting a float that does not fit is undefined in C++. NaN fails both tests.
    if (!(value >= -0x1p63 && value < 0x1p63)) [[unlikely]] {
      FAIL(std::format("{} does not fit in an int", value));
    }
    A = Value::ofInt(static_cast<int64_t>(value));
    NEXT;
  }
  OP(INT_TO_CHAR) : {
    if (B.bits() > 255) [[unlikely]] {
      FAIL(std::format("{} is not a char, which goes from 0 to 255", B.asInt()));
    }
    A = B;
    NEXT;
  }
  OP(SQRT) : A = Value::ofFloat(std::sqrt(B.asFloat())); NEXT;

  OP(JUMP) : pc += in.distance(); NEXT;
  OP(JUMP_IF_FALSE) : if (!A.asBool()) pc += in.sbx(); NEXT;
  OP(JUMP_IF_TRUE) : if (A.asBool()) pc += in.sbx(); NEXT;
  OP(JUMP_LT_I) : JUMP_WHEN((A.asInt() < B.asInt()) == in.c());
  OP(JUMP_LE_I) : JUMP_WHEN((A.asInt() <= B.asInt()) == in.c());
  OP(JUMP_EQ_I) : JUMP_WHEN((A.bits() == B.bits()) == in.c());
  OP(JUMP_LT_F) : JUMP_WHEN((A.asFloat() < B.asFloat()) == in.c());
  OP(JUMP_LE_F) : JUMP_WHEN((A.asFloat() <= B.asFloat()) == in.c());
  OP(FOR_LOOP) : {
    A = Value::ofInt(A.asInt() + 1);  // cannot overflow: a < b held before
    JUMP_WHEN(A.asInt() < B.asInt());
  }

  OP(CALL) : {
    calleeClosure = B.as<ClosureObject>();
    callee = calleeClosure->proto;
    goto enter;
  }
  OP(CALL_FN) : {
    calleeClosure = nullptr;
    callee = program_.functions[in.bx()].get();
  }
  enter : {
    Value* registers = r + frame->proto->registerCount;
    if (frameCount_ == kMaxFrames || registers + callee->registerCount > stackEnd) [[unlikely]] {
      FAIL("stack overflow");
    }
    frame->pc = copyArgs(pc, callee->paramCount, r, registers);
    for (Reg reg : callee->clearOnEntry) registers[reg] = Value();
    frame = &frames_[frameCount_++];
    *frame = {callee, calleeClosure, callee->code.data(), registers, in.a()};
    pc = frame->pc;
    r = registers;
    NEXT;
  }
  OP(RETURN) : {
    Value result = A;
    Reg dst = frame->result;
    --frameCount_;
    --frame;  // the script itself cannot return a value, so there is a caller
    pc = frame->pc;
    r = frame->registers;
    r[dst] = result;
    NEXT;
  }
  OP(RETURN_VOID) : {
    if (--frameCount_ == 0) return;
    --frame;
    pc = frame->pc;
    r = frame->registers;
    NEXT;
  }
  OP(CLOSURE) : {
    SAVE_PC();
    const Proto* proto = program_.functions[in.bx()].get();
    ClosureObject* closure = heap_.newClosure(proto);
    // Stored before the captures are copied: a recursive local function
    // captures its own register.
    A = Value::ofRef(closure);
    for (size_t i = 0; i < proto->captures.size(); ++i) {
      const Capture& capture = proto->captures[i];
      closure->captures()[i] =
          capture.fromRegister ? r[capture.index] : frame->closure->captures()[capture.index];
    }
    NEXT;
  }

  OP(NEW_ARRAY) : SAVE_PC(); A = Value::ofRef(heap_.newArray(in.b())); NEXT;
  OP(FILL) : {
    if (C.asInt() < 0) [[unlikely]] {
      FAIL(std::format("an array cannot have length {}", C.asInt()));
    }
    SAVE_PC();
    heap_.fill(A.as<ArrayObject>(), B, static_cast<size_t>(C.asInt()));
    NEXT;
  }
  OP(PUSH) : SAVE_PC(); heap_.push(A.as<ArrayObject>(), B); NEXT;
  OP(POP) : {
    auto& items = B.as<ArrayObject>()->items;
    if (items.empty()) [[unlikely]] FAIL("pop from an empty array");
    A = items.back();
    items.pop_back();
    NEXT;
  }
  OP(LEN_ARRAY) : A = Value::ofInt(static_cast<int64_t>(B.as<ArrayObject>()->items.size())); NEXT;
  OP(LEN_STRING) : A = Value::ofInt(B.as<StringObject>()->length); NEXT;
  OP(GET_INDEX) : {
    const auto& items = B.as<ArrayObject>()->items;
    uint64_t index = C.bits();  // a negative index becomes a huge one and fails the same test
    if (index >= items.size()) [[unlikely]] {
      FAIL(indexMessage(C.asInt(), items.size(), "an array"));
    }
    A = items[index];
    NEXT;
  }
  OP(SET_INDEX) : {
    auto& items = A.as<ArrayObject>()->items;
    uint64_t index = B.bits();
    if (index >= items.size()) [[unlikely]] {
      FAIL(indexMessage(B.asInt(), items.size(), "an array"));
    }
    items[index] = C;
    NEXT;
  }
  OP(CHAR_AT) : {
    std::string_view text = B.as<StringObject>()->view();
    uint64_t index = C.bits();
    if (index >= text.size()) [[unlikely]] {
      FAIL(indexMessage(C.asInt(), text.size(), "a string"));
    }
    A = Value::ofInt(static_cast<unsigned char>(text[index]));
    NEXT;
  }
  OP(SLICE_ARRAY) : {
    auto* array = B.as<ArrayObject>();
    int64_t from = C.asInt();
    int64_t to = r[pc++->a()].asInt();
    if (from < 0 || from > to || to > static_cast<int64_t>(array->items.size())) [[unlikely]] {
      FAIL(rangeMessage(from, to, array->items.size(), "an array"));
    }
    SAVE_PC();
    A = Value::ofRef(heap_.newSlice(array, from, to));
    NEXT;
  }
  OP(SLICE_STRING) : {
    auto* string = B.as<StringObject>();
    int64_t from = C.asInt();
    int64_t to = r[pc++->a()].asInt();
    if (from < 0 || from > to || to > string->length) [[unlikely]] {
      FAIL(rangeMessage(from, to, string->length, "a string"));
    }
    SAVE_PC();
    A = Value::ofRef(heap_.newSlice(string, from, to));
    NEXT;
  }
  OP(CONCAT) : {
    SAVE_PC();
    A = Value::ofRef(heap_.newConcat(B.as<StringObject>(), C.as<StringObject>()));
    NEXT;
  }
  OP(TO_STRING) : {
    SAVE_PC();
    A = Value::ofRef(heap_.newString(toString(B, program_.types[in.c()])));
    NEXT;
  }
  OP(CHAR_TO_STRING) : {
    A = Value::ofRef(heap_.oneByte(static_cast<unsigned char>(B.bits())));
    NEXT;
  }
  OP(NEW_STRUCT) : {
    SAVE_PC();
    const Type* type = program_.types[in.bx()];
    StructObject* object = heap_.newStruct(type);
    pc = copyArgs(pc, type->fields.size(), r, object->fields());
    A = Value::ofRef(object);
    NEXT;
  }
  OP(GET_FIELD) : {
    auto* object = B.as<StructObject>();
    if (!object) [[unlikely]] FAIL("cannot read a field of nil");
    A = object->fields()[in.c()];
    NEXT;
  }
  OP(SET_FIELD) : {
    auto* object = A.as<StructObject>();
    if (!object) [[unlikely]] FAIL("cannot set a field of nil");
    object->fields()[in.b()] = C;
    NEXT;
  }

  OP(PRINT) : {
    out_ << toString(A, program_.types[in.b()]) << static_cast<char>(in.c());
    NEXT;
  }
  OP(CLOCK) : A = Value::ofFloat(secondsNow()); NEXT;

  OP(ARGS) : NEXT;  // never reached: calls step over their arguments

#ifndef LOONIE_COMPUTED_GOTO
  }
#endif
}

}  // namespace loonie
