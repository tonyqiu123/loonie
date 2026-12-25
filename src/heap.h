// Heap objects and the mark-sweep garbage collector.
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include "blocks.h"
#include "types.h"
#include "value.h"

namespace loonie {

// Compiled programs read and write these objects directly, so their fields are plain
// data at offsets that src/native/layout.h knows.
struct alignas(8) Object {
  enum class Kind : uint8_t { String, Buffer, Array, Items, Struct, Closure, Cell };
  // Small objects are cells in blocks (see blocks.h), large ones have memory of their
  // own, and constants are not in the heap at all, so the collector ignores them.
  enum class Place : uint8_t { Cell, Large, Constant };

  constexpr explicit Object(Kind kind) : kind(kind) {}

  Kind kind;
  Place place = Place::Cell;
  ItemKind itemKind = ItemKind::Word;  // for arrays, and for cells, which hold one item
};

// Text that never changes. The bytes are in one of three places: right behind the
// object, in a buffer or another string that `owner` keeps alive, or outside the
// heap (a constant). Compiled programs read these fields too, so they are plain.
struct StringObject : Object {
  constexpr StringObject(const char* data, int64_t length, Object* owner)
      : Object(Kind::String), data(data), length(length), owner(owner) {}

  static constexpr StringObject constant(std::string_view text) {
    StringObject object(text.data(), static_cast<int64_t>(text.size()), nullptr);
    object.place = Place::Constant;
    return object;
  }

  std::string_view view() const { return {data, static_cast<size_t>(length)}; }
  char* ownBytes() { return reinterpret_cast<char*>(this + 1); }

  const char* data;
  int64_t length;
  Object* owner;
};

// The 256 strings that are one byte long, by their byte. They are constants, so compiled
// programs only have to compute the address of the one they need.
extern "C" std::array<StringObject, 256> loonie_byte_strings;

// Bytes that several strings share, with room at the end. Bytes are only ever
// added after `used`, so no string sees a change. That makes building a string
// piece by piece cheap: see Heap::newConcat.
struct BufferObject : Object {
  explicit BufferObject(int64_t capacity) : Object(Kind::Buffer), capacity(capacity) {}
  char* bytes() { return reinterpret_cast<char*>(this + 1); }

  int64_t capacity;
  int64_t used = 0;
};

// The memory for the items of one array, right behind the object.
struct ItemsObject : Object {
  ItemsObject() : Object(Kind::Items) {}
  Value* items() { return reinterpret_cast<Value*>(this + 1); }
  static ItemsObject* of(Value* items) { return reinterpret_cast<ItemsObject*>(items) - 1; }
};

struct ArrayObject : Object {
  explicit ArrayObject(ItemKind kind) : Object(Kind::Array) { itemKind = kind; }

  size_t itemSize() const { return itemKind == ItemKind::Byte ? 1 : sizeof(Value); }
  uint8_t* bytes() const { return reinterpret_cast<uint8_t*>(items); }
  Value get(int64_t i) const {
    return itemKind == ItemKind::Byte ? Value::ofInt(bytes()[i]) : items[i];
  }
  void set(int64_t i, Value value) {
    if (itemKind == ItemKind::Byte) {
      bytes()[i] = static_cast<uint8_t>(value.bits());
    } else {
      items[i] = value;
    }
  }

  // An array that is made with items has them right behind it, up to a certain length. So the
  // first item is there as soon as the array is, and not one step later. If the array grows,
  // they move to an ItemsObject.
  bool holdsItems() const {
    auto start = reinterpret_cast<uintptr_t>(items);
    // The items of an ItemsObject in the next cell are as near, but not at a multiple of 16.
    return start - reinterpret_cast<uintptr_t>(this + 1) <= 8 &&
           (place == Place::Large || start % 16 == 0);
  }

  void setAll(Value value) {
    if (itemKind == ItemKind::Byte) {
      std::fill_n(bytes(), size, static_cast<uint8_t>(value.bits()));
    } else {
      std::fill_n(items, size, value);
    }
  }

  Value* items = nullptr;  // null if there never were any. See itemKind
  int64_t size = 0;
  int64_t capacity = 0;
};

// The field values sit in memory right behind the object, so creating a struct
// is one allocation. Closures do the same with their captured values. Without
// alignas the size would not be a multiple of 8 where pointers have 4 bytes.
struct alignas(Value) StructObject : Object {
  explicit StructObject(const Type* type) : Object(Kind::Struct), type(type) {}
  Value* fields() { return reinterpret_cast<Value*>(this + 1); }
  const Type* type;
};

// What the collector has to know about the captured values of a function.
struct ClosureShape {
  int64_t count = 0;
  const uint8_t* isRef = nullptr;  // one entry per captured value, 1 for references
};

struct alignas(Value) ClosureObject : Object {
  ClosureObject(const void* code, const ClosureShape* shape)
      : Object(Kind::Closure), code(code), shape(shape) {}
  Value* captures() { return reinterpret_cast<Value*>(this + 1); }
  const void* code;  // the Proto in the VM, machine code in a compiled program
  const ClosureShape* shape;
};

// Holds one variable that a function and its closures share and change.
struct CellObject : Object {
  CellObject(Value value, bool isRef) : Object(Kind::Cell), value(value) {
    if (isRef) itemKind = ItemKind::Ref;
  }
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
    // Collect before every allocation, to expose missing roots. All objects get memory
    // of their own then, so that a tool like ASan sees every use of a freed one.
    bool stress = false;
    size_t maxBytes = size_t{1} << 30;
    // Where to keep the free cells, one run for each cell size. Compiled programs pass
    // a table that they can reach themselves. Null: the heap makes its own.
    Run* runs = nullptr;
  };

  // Options::maxBytes from what a user has written: a number of MB. Nothing if it is none.
  static std::optional<size_t> parseLimit(std::string_view megabytes);

  // `markRoots` must call mark() on every root.
  Heap(std::function<void()> markRoots, Options options);
  ~Heap();
  Heap(const Heap&) = delete;
  Heap& operator=(const Heap&) = delete;

  StringObject* newString(std::string_view text);
  // `left` + `right`. If `left` ends where the used part of its buffer ends, the
  // new bytes go right behind it and nothing is copied but `right`.
  StringObject* newConcat(StringObject* left, StringObject* right);

  // For a loop in compiled code that builds a string by itself. `owner` is the string that
  // it starts with, or the buffer it got before. The result has the text and room for
  // `more` bytes, and nobody else adds to it until finishString().
  BufferObject* growString(Object* owner, std::string_view text, int64_t more);
  StringObject* finishString(Object* owner, std::string_view text);
  static StringObject* oneByte(unsigned char byte) { return &loonie_byte_strings[byte]; }
  // `whole`[from..to], which must be inside. A long slice shares the bytes.
  StringObject* newSlice(StringObject* whole, int64_t from, int64_t to);
  // The caller must set all items of a new array before anything else is allocated.
  ArrayObject* newArray(ItemKind kind, uint64_t length = 0);
  // A new array with a copy of the items whole[from..to].
  ArrayObject* newSlice(ArrayObject* whole, int64_t from, int64_t to);
  StructObject* newStruct(const Type* type);
  ClosureObject* newClosure(const void* code, const ClosureShape* shape);
  CellObject* newCell(Value value, bool isRef);

  // Array growth goes through the heap so that its bytes are counted.
  void push(ArrayObject* array, Value value);
  void fill(ArrayObject* array, Value value, uint64_t count);  // the array is empty
  // Makes room for at least one more item. It helps to know how many are likely to come.
  void grow(ArrayObject* array, int64_t expected = 1);

  void mark(Object* object);
  void collect();
  Stats stats() const;

  // For compiled programs, when the run for this size is used up: an object with this
  // header. The caller has to fill in the rest.
  Object* allocate(size_t bytes, Object header);

 private:
  // How much new objects may take between two collections, see limitFor(). The least is what
  // fits into the caches of most processors: a program that keeps little is faster if it
  // uses the same memory again and again than with fresh memory.
  static constexpr size_t kLeastRoom = size_t{1} << 20;
  static constexpr size_t kRoomForSmallHeaps = size_t{32} << 20;
  // See returnMemory().
  static constexpr size_t kLeastToReturn = size_t{16} << 20;
  static constexpr int kTimesAsMuch = 16;
  // Longer arrays get an ItemsObject at once. It can often grow without being copied, and next
  // to the work for so many items, one step more is nothing.
  static constexpr size_t kMostBytesBehind = 4096;
  // Shorter results of newConcat and newSlice are copied and share nothing.
  static constexpr int64_t kSmallestBuffer = 64;

  // In front of every large object.
  // The items of a long array come 8 bytes after the start of their object. With 24 bytes in front
  // of it, they start at a multiple of 16. So no pair of floats that is loaded at once lies in two
  // cache lines. For short arrays the space would cost more than that gains.
  struct LargeHeader {
    size_t bytes;
    uint32_t index;  // in large_
    bool isMarked;
    uint64_t unused;
    Object* object() { return reinterpret_cast<Object*>(this + 1); }
    static LargeHeader* of(Object* object) { return reinterpret_cast<LargeHeader*>(object) - 1; }
  };

  // What the heap holds. The free cells of the current runs count as used up.
  struct Usage {
    size_t bytes = 0;
    size_t objects = 0;
  };

  template <typename T, typename... Args>
  T* create(size_t extraBytes, Args&&... args);
  StringObject* createString(std::string_view first, std::string_view second);
  void prepare(uint64_t bytes);  // 64 bits also where size_t has 32
  void makeRoom(uint64_t bytes);
  bool isLarge(size_t bytes) const { return bytes > kLargestCell || options_.stress; }
  Object* take(size_t bytes);
  Object* takeLarge(size_t bytes);
  void refill(size_t index);
  size_t limitFor(size_t live) const;
  Usage unusedInRuns() const;
  bool setMark(Object* object);
  void markChildren(Object* object);
  void clearMarks();
  void sweep();
  void returnMemory(size_t used);
  void setCapacity(ArrayObject* array, size_t capacity);
  ItemsObject* growLarge(ItemsObject* items, size_t bytes);

  std::function<void()> markRoots_;
  Options options_;
  std::vector<Run> ownRuns_;
  Run* runs_;                   // the current run of each space
  std::vector<Space> spaces_;   // one for each cell size
  BlockPool pool_;
  std::vector<LargeHeader*> large_;
  std::vector<Object*> pending_;  // marked, but children not visited yet
  size_t nextCollection_;
  Usage used_;
  size_t mostUsed_ = 0;     // in bytes, since the last time that returnMemory() gave some back
  uint64_t madeSince_ = 0;  // bytes of new objects since the program needs far less than that
  Stats stats_;
};

}  // namespace loonie
