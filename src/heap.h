// Heap objects and the mark-sweep garbage collector.
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <stdexcept>
#include <string>
#include <vector>

#include "types.h"
#include "value.h"

namespace loonie {

struct Proto;

struct Object {
  enum class Kind : uint8_t { String, Array, Struct, Closure, Cell };

  explicit Object(Kind kind) : kind(kind) {}

  Object* next = nullptr;  // every heap object is in one linked list
  Kind kind;
  bool marked = false;
};

struct StringObject : Object {
  explicit StringObject(std::string text) : Object(Kind::String), text(std::move(text)) {}
  std::string text;  // never changes
};

struct ArrayObject : Object {
  explicit ArrayObject(bool itemsAreRefs) : Object(Kind::Array), itemsAreRefs(itemsAreRefs) {}
  bool itemsAreRefs;
  std::vector<Value> items;
};

// The field values sit in memory right behind the object, so creating a struct
// is one allocation. Closures do the same with their captured values.
struct StructObject : Object {
  explicit StructObject(const Type* type) : Object(Kind::Struct), type(type) {}
  Value* fields() { return reinterpret_cast<Value*>(this + 1); }
  const Type* type;
};

struct ClosureObject : Object {
  explicit ClosureObject(const Proto* proto) : Object(Kind::Closure), proto(proto) {}
  Value* captures() { return reinterpret_cast<Value*>(this + 1); }
  const Proto* proto;
};

// Holds one variable that a function and its closures share and change.
struct CellObject : Object {
  CellObject(Value value, bool isRef) : Object(Kind::Cell), isRef(isRef), value(value) {}
  bool isRef;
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

  // `markRoots` must call mark() on every root. With `stress` the collector
  // runs before every allocation, which exposes any missing root quickly.
  Heap(std::function<void()> markRoots, bool stress)
      : markRoots_(std::move(markRoots)), stress_(stress) {}
  ~Heap();
  Heap(const Heap&) = delete;
  Heap& operator=(const Heap&) = delete;

  StringObject* newString(std::string text);
  ArrayObject* newArray(bool itemsAreRefs);
  StructObject* newStruct(const Type* type);
  ClosureObject* newClosure(const Proto* proto);
  CellObject* newCell(Value value, bool isRef);

  // Array growth goes through the heap so that its bytes are counted.
  void push(ArrayObject* array, Value value);
  void fill(ArrayObject* array, Value value, size_t count);

  void mark(Object* object);
  void collect();
  const Stats& stats() const { return stats_; }

 private:
  static constexpr size_t kFirstCollection = 1 << 20;  // 1 MiB
  static constexpr size_t kMaxBytes = size_t{1} << 30;  // 1 GiB

  template <typename T, typename... Args>
  T* create(size_t extraBytes, Args&&... args);
  void prepare(size_t bytes);
  void add(size_t bytes);
  void markChildren(Object* object);
  void sweep();
  static size_t sizeOf(Object* object);
  static void destroy(Object* object);

  std::function<void()> markRoots_;
  bool stress_;
  Object* objects_ = nullptr;
  std::vector<Object*> pending_;  // marked, but children not visited yet
  size_t nextCollection_ = kFirstCollection;
  Stats stats_;
};

}  // namespace loonie
