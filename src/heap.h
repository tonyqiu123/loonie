// Heap objects and the mark-sweep garbage collector.
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include "types.h"
#include "value.h"

namespace loonie {

// Compiled programs read and write these objects directly, so their fields are plain
// data at offsets that src/native/layout.h knows.
struct Object {
  enum class Kind : uint8_t { String, Buffer, Array, Struct, Closure, Cell };

  explicit Object(Kind kind) : kind(kind) {}

  Object* next = nullptr;  // every heap object is in one linked list
  Kind kind;
  bool marked = false;
  bool itemsAreRefs = false;  // for arrays and cells: whether the collector looks inside
};

// Text that never changes. The bytes are in one of three places: right behind the
// object, in a buffer or another string that `owner` keeps alive, or outside the
// heap (a constant). Compiled programs read these fields too, so they are plain.
struct StringObject : Object {
  StringObject(const char* data, int64_t length, Object* owner)
      : Object(Kind::String), data(data), length(length), owner(owner) {}

  // A constant lives outside the heap. It counts as marked from the start, so the
  // collector never touches it.
  static StringObject constant(std::string_view text) {
    StringObject object(text.data(), static_cast<int64_t>(text.size()), nullptr);
    object.marked = true;
    return object;
  }

  std::string_view view() const { return {data, static_cast<size_t>(length)}; }
  char* ownBytes() { return reinterpret_cast<char*>(this + 1); }

  const char* data;
  int64_t length;
  Object* owner;
};

// Bytes that several strings share, with room at the end. Bytes are only ever
// added after `used`, so no string sees a change. That makes building a string
// piece by piece cheap: see Heap::newConcat.
struct BufferObject : Object {
  explicit BufferObject(int64_t capacity) : Object(Kind::Buffer), capacity(capacity) {}
  char* bytes() { return reinterpret_cast<char*>(this + 1); }

  int64_t capacity;
  int64_t used = 0;
};

struct ArrayObject : Object {
  explicit ArrayObject(bool refs) : Object(Kind::Array) { itemsAreRefs = refs; }
  Value* items = nullptr;  // from malloc, or null
  int64_t size = 0;
  int64_t capacity = 0;
};

// The field values sit in memory right behind the object, so creating a struct
// is one allocation. Closures do the same with their captured values.
struct StructObject : Object {
  explicit StructObject(const Type* type) : Object(Kind::Struct), type(type) {}
  Value* fields() { return reinterpret_cast<Value*>(this + 1); }
  const Type* type;
};

// What the collector has to know about the captured values of a function.
struct ClosureShape {
  int64_t count = 0;
  const uint8_t* isRef = nullptr;  // one entry per captured value, 1 for references
};

struct ClosureObject : Object {
  ClosureObject(const void* code, const ClosureShape* shape)
      : Object(Kind::Closure), code(code), shape(shape) {}
  Value* captures() { return reinterpret_cast<Value*>(this + 1); }
  const void* code;  // the Proto in the VM, machine code in a compiled program
  const ClosureShape* shape;
};

// Holds one variable that a function and its closures share and change.
struct CellObject : Object {
  CellObject(Value value, bool isRef) : Object(Kind::Cell), value(value) { itemsAreRefs = isRef; }
  Value value;
};

// Formats a value the way print shows it. Strings get quotes when `quoted` is
// set, which is also how they appear inside arrays and structs.
std::string toString(Value value, const Type* type, bool quoted = false);

struct OutOfMemory : std::runtime_error {
  using std::runtime_error::runtime_error;
};

// A collection can only start right before memory is taken, inside new...(),
// push() or fill(). At that moment every operand of the running instruction is
// still in a register and nothing half built exists, so the roots reach
// everything that is alive.
class Heap {
 public:
  struct Stats {
    size_t collections = 0;
    size_t objectsFreed = 0;
    size_t bytes = 0;      // in use now
    size_t peakBytes = 0;
  };

  struct Options {
    bool stress = false;  // collect before every allocation, to expose missing roots
    size_t maxBytes = size_t{1} << 30;
  };

  // `markRoots` must call mark() on every root.
  Heap(std::function<void()> markRoots, Options options);
  ~Heap();
  Heap(const Heap&) = delete;
  Heap& operator=(const Heap&) = delete;

  StringObject* newString(std::string_view text);
  // `left` + `right`. If `left` ends where the used part of its buffer ends, the
  // new bytes go right behind it and nothing is copied but `right`.
  StringObject* newConcat(StringObject* left, StringObject* right);
  // The string that is just this byte. All 256 exist from the start.
  StringObject* oneByte(unsigned char byte) { return &oneByteStrings_[byte]; }
  // `whole`[from..to], which must be inside. A long slice shares the bytes.
  StringObject* newSlice(StringObject* whole, int64_t from, int64_t to);
  // The caller must set all items of a new array before anything else is allocated.
  ArrayObject* newArray(bool itemsAreRefs, size_t length = 0);
  // A new array with a copy of the items whole[from..to].
  ArrayObject* newSlice(ArrayObject* whole, int64_t from, int64_t to);
  StructObject* newStruct(const Type* type);
  ClosureObject* newClosure(const void* code, const ClosureShape* shape);
  CellObject* newCell(Value value, bool isRef);

  // Array growth goes through the heap so that its bytes are counted.
  void push(ArrayObject* array, Value value);
  void fill(ArrayObject* array, Value value, size_t count);
  void grow(ArrayObject* array);  // makes room for at least one more item

  void mark(Object* object);
  void collect();
  const Stats& stats() const { return stats_; }

 private:
  static constexpr size_t kFirstCollection = 1 << 20;  // 1 MiB
  // Shorter results of newConcat and newSlice are copied and share nothing.
  static constexpr int64_t kSmallestBuffer = 64;

  template <typename T, typename... Args>
  T* create(size_t extraBytes, Args&&... args);
  StringObject* createString(std::string_view first, std::string_view second);
  void prepare(size_t bytes);
  void add(size_t bytes);
  void markChildren(Object* object);
  void sweep();
  void setCapacity(ArrayObject* array, size_t capacity);
  static size_t sizeOf(Object* object);
  static void destroy(Object* object);

  std::function<void()> markRoots_;
  Options options_;
  Object* objects_ = nullptr;
  std::vector<Object*> pending_;  // marked, but children not visited yet
  std::vector<StringObject> oneByteStrings_;
  size_t nextCollection_ = kFirstCollection;
  Stats stats_;
};

}  // namespace loonie
