#include "heap.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <new>
#include <utility>

#ifdef __GLIBC__
#include <malloc.h>
#endif

#include "huge_pages.h"
#include "text.h"

namespace loonie {

// The fields behind a struct or closure need the object size to keep them aligned.
static_assert(sizeof(StructObject) % alignof(Value) == 0);
static_assert(sizeof(ClosureObject) % alignof(Value) == 0);

namespace {

// Every byte once, for the strings that are one byte long.
constexpr std::array<char, 256> kBytes = [] {
  std::array<char, 256> bytes{};
  for (int i = 0; i < 256; ++i) bytes[i] = static_cast<char>(i);
  return bytes;
}();

template <size_t... I>
constexpr std::array<StringObject, 256> stringsOf(std::index_sequence<I...>) {
  return {StringObject::constant({&kBytes[I], 1})...};
}

}  // namespace

constinit std::array<StringObject, 256> loonie_byte_strings =
    stringsOf(std::make_index_sequence<256>());

Heap::Heap(std::function<void()> markRoots, Options options)
    : markRoots_(std::move(markRoots)), options_(options), runs_(options.runs) {
  for (int i = 1; i <= kCellSizes; ++i) spaces_.emplace_back(i * kCellStep);
  if (!runs_) {
    ownRuns_.resize(kCellSizes);
    runs_ = ownRuns_.data();
  }
  nextCollection_ = limitFor(0);
}

Heap::~Heap() {
  for (LargeHeader* large : large_) std::free(large);
  for (const Space& space : spaces_) {
    for (CellBlock* block : space.blocks()) pool_.put(block);
  }
}

// --- Printing ---

namespace {

// Structs can contain themselves, so printing stops at this depth.
constexpr int kMaxPrintDepth = 4;

// With a quote, the text is shown the way a program would write it.
void appendText(std::string& out, std::string_view text, char quote) {
  if (!quote) {
    out += text;
    return;
  }
  out += quote;
  for (char c : text) {
    if (c == '\n') {
      out += "\\n";
    } else if (c == '\t') {
      out += "\\t";
    } else {
      if (c == quote || c == '\\') out += '\\';
      out += c;
    }
  }
  out += quote;
}

void append(std::string& out, Value value, const Type* type, bool quoted, int depth);

void appendVariant(std::string& out, Value value, const Type* type, int depth) {
  const std::vector<Variant>& variants = type->variants;
  // The values start at `payload`, except in a Nullable enum, where `value` is the payload.
  const Value* payload = &value;
  size_t number = 0;
  switch (type->form) {
    case EnumForm::Index: number = static_cast<size_t>(value.asInt()); break;
    case EnumForm::Nullable: {
      size_t empty = variants[0].payload.empty() ? 0 : 1;
      number = value.asRef() ? 1 - empty : empty;
      break;
    }
    case EnumForm::Object: {
      const Value* fields = value.as<StructObject>()->fields();
      number = static_cast<size_t>(fields[0].asInt());
      payload = fields + 1;
      break;
    }
  }
  const Variant& variant = variants[number];
  out += variant.name;
  if (variant.payload.empty()) return;
  // Only an object of its own counts for the depth, and Some(node) is none.
  bool isObject = type->form == EnumForm::Object;
  if (isObject && depth == kMaxPrintDepth) {
    out += "(...)";
    return;
  }
  out += "(";
  for (size_t i = 0; i < variant.payload.size(); ++i) {
    if (i) out += ", ";
    append(out, payload[i], variant.payload[i], true, depth + (isObject ? 1 : 0));
  }
  out += ")";
}

// {"a": 1, "b": 2}, or {"a", "b"} for a set. A hash below zero marks a removed entry.
void appendMap(std::string& out, const Value* fields, const Type* type, int depth) {
  bool isSet = type->isSet();
  if (isSet) {
    fields = fields[0].as<StructObject>()->fields();
    type = type->fields[0].type;
  }
  auto* keys = fields[0].as<ArrayObject>();
  auto* values = fields[1].as<ArrayObject>();
  auto* hashes = fields[2].as<ArrayObject>();
  bool isFirst = true;
  out += "{";
  for (int64_t i = 0; i < hashes->size; ++i) {
    if (hashes->get(i).asInt() < 0) continue;
    if (!isFirst) out += ", ";
    isFirst = false;
    append(out, keys->get(i), type->fields[0].type->element, true, depth + 1);
    if (isSet) continue;
    out += ": ";
    append(out, values->get(i), type->fields[1].type->element, true, depth + 1);
  }
  out += "}";
}

void append(std::string& out, Value value, const Type* type, bool quoted, int depth) {
  switch (type->kind) {
    case Type::Kind::Error:
    case Type::Kind::Parameter:
    case Type::Kind::Unknown:
    case Type::Kind::Void: break;
    case Type::Kind::Int: out += std::to_string(value.asInt()); break;
    case Type::Kind::Float: out += floatToString(value.asFloat()); break;
    case Type::Kind::Bool: out += value.asBool() ? "true" : "false"; break;
    case Type::Kind::Function: out += "<" + type->name + ">"; break;
    case Type::Kind::Enum: appendVariant(out, value, type, depth); break;
    case Type::Kind::Char: {
      char byte = static_cast<char>(value.bits());
      appendText(out, {&byte, 1}, quoted ? '\'' : '\0');
      break;
    }
    case Type::Kind::String:
      appendText(out, value.as<StringObject>()->view(), quoted ? '"' : '\0');
      break;
    case Type::Kind::Array: {
      if (depth == kMaxPrintDepth) {
        out += "[...]";
        break;
      }
      auto* array = value.as<ArrayObject>();
      out += "[";
      for (int64_t i = 0; i < array->size; ++i) {
        if (i) out += ", ";
        append(out, array->get(i), type->element, true, depth + 1);
      }
      out += "]";
      break;
    }
    case Type::Kind::Struct: {
      std::string name = type->shortName();
      if (depth == kMaxPrintDepth) {
        out += name + "(...)";
        break;
      }
      Value* fields = value.as<StructObject>()->fields();
      if (type->isMap() || type->isSet()) {
        appendMap(out, fields, type, depth);
        break;
      }
      out += name + "(";
      for (size_t i = 0; i < type->fields.size(); ++i) {
        if (i) out += ", ";
        if (!type->isTuple()) out += type->fields[i].name + ": ";
        append(out, fields[i], type->fields[i].type, true, depth + 1);
      }
      out += ")";
      break;
    }
  }
}

}  // namespace

std::string toString(Value value, const Type* type, bool quoted) {
  std::string out;
  append(out, value, type, quoted, 0);
  return out;
}

// --- Allocation ---

// Array lengths are cut off here, which is far over any limit, so that computing
// their size in bytes cannot overflow.
static constexpr uint64_t kTooManyItems = uint64_t{1} << 48;

static size_t spaceFor(size_t bytes) { return (bytes - 1) / kCellStep; }

// Called before memory is taken: the only place where a collection starts.
inline void Heap::prepare(uint64_t bytes) {
  if (options_.stress || used_.bytes + bytes > nextCollection_) makeRoom(bytes);
}

void Heap::makeRoom(uint64_t bytes) {
  collect();
  if (used_.bytes + bytes > options_.maxBytes) {
    throw OutOfMemory(joined("out of memory (the limit is ", options_.maxBytes >> 20, " MB)"));
  }
}

std::optional<size_t> Heap::parseLimit(std::string_view megabytes) {
  size_t number = 0;
  const char* end = megabytes.data() + megabytes.size();
  auto [rest, error] = std::from_chars(megabytes.data(), end, number);
  bool fits = number > 0 && number <= std::numeric_limits<size_t>::max() >> 20;
  if (error != std::errc() || rest != end || !fits) return std::nullopt;
  return number << 20;
}

// How much may be in use before the next collection, if `live` is in use now.
size_t Heap::limitFor(size_t live) const {
  // A collection takes time for everything that is alive. So the more that is, the more
  // new objects there should be between two of them: then the work for one new object stays
  // the same, however large the heap is. Three times as much is three times cheaper than
  // once, but only while the heap is small does nobody miss the memory.
  size_t room = std::max({kLeastRoom, live, std::min(live * 3, kRoomForSmallHeaps)});
  size_t limit = live + room;
  if (limit <= options_.maxBytes) return limit;
  // Go a little over the maximum rather than collect for every few bytes near it.
  return std::max(options_.maxBytes, live + options_.maxBytes / 32);
}

Object* Heap::allocate(size_t bytes, Object header) {
  prepare(bytes);
  Object* object = take(bytes);
  header.place = object->place;
  *object = header;
  return object;
}

// The caller has called prepare(). The result has the right place in its header.
Object* Heap::take(size_t bytes) {
  if (isLarge(bytes)) return takeLarge(bytes);
  Run& run = runs_[spaceFor(bytes)];
  if (run.next == run.end) refill(spaceFor(bytes));
  auto* cell = reinterpret_cast<Object*>(run.next);
  run.next += cellSizeFor(bytes);
  cell->place = Object::Place::Cell;
  return cell;
}

Object* Heap::takeLarge(size_t bytes) {
  auto* large = static_cast<LargeHeader*>(std::malloc(sizeof(LargeHeader) + bytes));
  if (!large) throw std::bad_alloc();
  useHugePages(large, bytes);
  *large = {.bytes = bytes, .index = static_cast<uint32_t>(large_.size()), .isMarked = false};
  large_.push_back(large);
  used_.bytes += bytes;
  ++used_.objects;
  large->object()->place = Object::Place::Large;
  return large->object();
}

void Heap::refill(size_t index) {
  Space& space = spaces_[index];
  Run run = space.nextRun();
  if (run.next == run.end) {
    space.add(pool_.take(space.cellSize()));
    run = space.nextRun();
  }
  runs_[index] = run;
  size_t bytes = run.end - run.next;
  used_.bytes += bytes;
  used_.objects += bytes / space.cellSize();
}

Heap::Usage Heap::unusedInRuns() const {
  Usage unused;
  for (int i = 0; i < kCellSizes; ++i) {
    size_t bytes = runs_[i].end - runs_[i].next;
    unused.bytes += bytes;
    unused.objects += bytes / spaces_[i].cellSize();
  }
  return unused;
}

Heap::Stats Heap::stats() const {
  Stats stats = stats_;
  stats.bytes = used_.bytes - unusedInRuns().bytes;
  stats.peakBytes = std::max(stats.peakBytes, stats.bytes);
  return stats;
}

template <typename T, typename... Args>
T* Heap::create(size_t extraBytes, Args&&... args) {
  Object* memory = take(sizeof(T) + extraBytes);
  Object::Place place = memory->place;
  T* object = new (memory) T(std::forward<Args>(args)...);
  object->place = place;
  return object;
}

// A string with its bytes right behind it. The caller has called prepare().
StringObject* Heap::createString(std::string_view first, std::string_view second) {
  size_t length = first.size() + second.size();
  auto* string = create<StringObject>(length, nullptr, static_cast<int64_t>(length), nullptr);
  first.copy(string->ownBytes(), first.size());
  second.copy(string->ownBytes() + first.size(), second.size());
  string->data = string->ownBytes();
  return string;
}

StringObject* Heap::newString(std::string_view text) {
  prepare(sizeof(StringObject) + text.size());
  return createString(text, "");
}

StringObject* Heap::newConcat(StringObject* left, StringObject* right) {
  if (left->length == 0) return right;
  if (right->length == 0) return left;
  int64_t length = left->length + right->length;

  if (left->owner && left->owner->kind == Object::Kind::Buffer) {
    auto* buffer = static_cast<BufferObject*>(left->owner);
    bool endsAtUsed = left->data + left->length == buffer->bytes() + buffer->used;
    if (endsAtUsed && buffer->capacity - buffer->used >= right->length) {
      prepare(sizeof(StringObject));
      std::memcpy(buffer->bytes() + buffer->used, right->data, right->length);
      buffer->used += right->length;
      return create<StringObject>(0, left->data, length, buffer);
    }
  }
  if (length < kSmallestBuffer) {
    prepare(sizeof(StringObject) + length);
    return createString(left->view(), right->view());
  }
  // Twice the space that is needed now, so that n appends copy O(n) bytes in total.
  int64_t capacity = length * 2;
  prepare(sizeof(BufferObject) + capacity + sizeof(StringObject));
  auto* buffer = create<BufferObject>(capacity, capacity);
  std::memcpy(buffer->bytes(), left->data, left->length);
  std::memcpy(buffer->bytes() + left->length, right->data, right->length);
  buffer->used = length;
  return create<StringObject>(0, buffer->bytes(), length, buffer);
}

BufferObject* Heap::growString(Object* owner, std::string_view text, int64_t more) {
  auto length = static_cast<int64_t>(text.size());
  if (owner->kind == Object::Kind::String) {
    if (Object* shared = static_cast<StringObject*>(owner)->owner) owner = shared;
  }
  if (owner->kind == Object::Kind::Buffer) {
    auto* buffer = static_cast<BufferObject*>(owner);
    bool isWhole = text.data() == buffer->bytes() && length == buffer->used;
    if (isWhole && buffer->capacity - length >= more) {
      buffer->used = buffer->capacity;  // so everybody else finds it full
      return buffer;
    }
  }
  int64_t capacity = std::max(kSmallestBuffer, (length + more) * 2);
  prepare(sizeof(BufferObject) + capacity);
  auto* buffer = create<BufferObject>(capacity, capacity);
  text.copy(buffer->bytes(), text.size());
  buffer->used = capacity;
  return buffer;
}

StringObject* Heap::finishString(Object* owner, std::string_view text) {
  // Without an append, it is still the string that the loop has started with.
  if (owner->kind == Object::Kind::String) return static_cast<StringObject*>(owner);
  auto length = static_cast<int64_t>(text.size());
  if (length < kSmallestBuffer) return newString(text);
  static_cast<BufferObject*>(owner)->used = length;  // others may append again
  prepare(sizeof(StringObject));
  return create<StringObject>(0, text.data(), length, owner);
}

StringObject* Heap::newSlice(StringObject* whole, int64_t from, int64_t to) {
  int64_t length = to - from;
  if (length == whole->length) return whole;
  if (length == 1) return oneByte(static_cast<unsigned char>(whole->data[from]));
  if (length < kSmallestBuffer) return newString(whole->view().substr(from, length));
  prepare(sizeof(StringObject));
  // The bytes belong to the owner of `whole`, or to `whole` itself.
  Object* owner = whole->owner ? whole->owner : whole;
  return create<StringObject>(0, whole->data + from, length, owner);
}

ArrayObject* Heap::newSlice(ArrayObject* whole, int64_t from, int64_t to) {
  ArrayObject* slice = newArray(whole->itemKind, static_cast<size_t>(to - from));
  size_t size = whole->itemSize();
  std::copy(whole->bytes() + from * size, whole->bytes() + to * size, slice->bytes());
  return slice;
}

ArrayObject* Heap::newArray(ItemKind kind, uint64_t length) {
  length = std::min(length, kTooManyItems);
  size_t itemSize = ArrayObject(kind).itemSize();
  size_t bytes = (length * itemSize + 15) / 16 * 16;
  prepare(sizeof(ArrayObject) + bytes);
  ArrayObject* array;
  if (bytes > 0 && bytes <= kMostBytesBehind) {
    // Items start at a multiple of 16. So do cells, but large objects start 8 bytes later.
    size_t start = sizeof(ArrayObject) + (isLarge(sizeof(ArrayObject) + bytes) ? 8 : 0);
    size_t gap = start % 16;  // 0 or 8
    array = create<ArrayObject>(gap + bytes, kind);
    array->items = reinterpret_cast<Value*>(reinterpret_cast<char*>(array + 1) + gap);
    array->capacity = static_cast<int64_t>(bytes / itemSize);
  } else {
    array = create<ArrayObject>(0, kind);
    if (length > 0) setCapacity(array, length);
  }
  array->size = static_cast<int64_t>(length);
  return array;
}

StructObject* Heap::newStruct(const Type* type) {
  size_t extra = type->fields.size() * sizeof(Value);
  prepare(sizeof(StructObject) + extra);
  return create<StructObject>(extra, type);
}

ClosureObject* Heap::newClosure(const void* code, const ClosureShape* shape) {
  size_t extra = shape->count * sizeof(Value);
  prepare(sizeof(ClosureObject) + extra);
  return create<ClosureObject>(extra, code, shape);
}

CellObject* Heap::newCell(Value value, bool isRef) {
  prepare(sizeof(CellObject));
  return create<CellObject>(0, value, isRef);
}

void Heap::push(ArrayObject* array, Value value) {
  if (array->size == array->capacity) grow(array);
  array->set(array->size++, value);
}

// As many as fit into the next multiple of 16 bytes, together with the header.
static size_t bytesForItems(size_t bytes) { return (bytes + 7) / 16 * 16 + 8; }
// Whether an ItemsObject with so many bytes of items fits into a cell.
static bool isSmall(size_t bytes) { return sizeof(ItemsObject) + bytes <= kLargestCell; }

void Heap::grow(ArrayObject* array, int64_t expected) {
  // Whoever expects them can be wrong, so that is worth only so much memory.
  constexpr int64_t kMostBytesAhead = 4096;
  size_t itemSize = array->itemSize();
  int64_t ahead = std::clamp<int64_t>(expected, 1, kMostBytesAhead / array->itemSize());
  size_t doubled = std::max<size_t>(4, array->capacity * 2);
  size_t capacity = std::max<size_t>(doubled, array->size + ahead);
  if (capacity > doubled && isSmall(capacity * itemSize)) {
    // Every size of cell in use takes a block. If arrays had all sizes, that would be much memory
    // for few objects, and collections come sooner. So small ones only have those of doubling.
    size_t bytes = bytesForItems(doubled * itemSize);
    while (bytes < capacity * itemSize) bytes = bytesForItems(bytes * 2);
    if (isSmall(bytes)) capacity = bytes / itemSize;
  }
  prepare(capacity * itemSize);  // the old items may stay until the next collection
  setCapacity(array, capacity);
}

void Heap::fill(ArrayObject* array, Value value, uint64_t count) {
  if (count > 0) {
    count = std::min(count, kTooManyItems);
    prepare(count * array->itemSize());
    setCapacity(array, count);
  }
  array->size = static_cast<int64_t>(count);
  array->setAll(value);
}

// The caller has called prepare().
void Heap::setCapacity(ArrayObject* array, size_t capacity) {
  size_t extra = bytesForItems(capacity * array->itemSize());
  bool hasObject = array->items && !array->holdsItems();
  if (hasObject && ItemsObject::of(array->items)->place == Object::Place::Large) {
    array->items = growLarge(ItemsObject::of(array->items), sizeof(ItemsObject) + extra)->items();
  } else {
    auto* items = create<ItemsObject>(extra);
    std::copy_n(array->bytes(), array->size * array->itemSize(),
                reinterpret_cast<uint8_t*>(items->items()));
    array->items = items->items();
  }
  array->capacity = static_cast<int64_t>(extra / array->itemSize());
}

// Nothing but its array refers to `items`, so they can move, which is often possible
// without copying them.
ItemsObject* Heap::growLarge(ItemsObject* items, size_t bytes) {
  LargeHeader* old = LargeHeader::of(items);
  used_.bytes += bytes - old->bytes;
  auto* large = static_cast<LargeHeader*>(std::realloc(old, sizeof(LargeHeader) + bytes));
  if (!large) throw std::bad_alloc();
  useHugePages(large, bytes);
  large->bytes = bytes;
  large_[large->index] = large;
  return static_cast<ItemsObject*>(large->object());
}

// --- Collection ---

void Heap::collect() {
  Usage unused = unusedInRuns();
  used_.bytes -= unused.bytes;
  used_.objects -= unused.objects;
  ++stats_.collections;
  stats_.peakBytes = std::max(stats_.peakBytes, used_.bytes);

  clearMarks();
  markRoots_();
  // A work list and not recursion: a long linked list would overflow the C++ stack.
  while (!pending_.empty()) {
    Object* object = pending_.back();
    pending_.pop_back();
    markChildren(object);
  }

  Usage before = used_;
  sweep();
  stats_.objectsFreed += before.objects - used_.objects;
  nextCollection_ = limitFor(used_.bytes);
  // Keep as many empty blocks as can be needed until then.
  pool_.shrink((nextCollection_ - used_.bytes) / CellBlock::bytesForCells() + 1);
  returnMemory(before.bytes);
}

// By itself, glibc only gives back what is free at the end of its memory. After a phase that needs
// much, one object there keeps all of it, for as long as the program runs. But to get memory from
// the system again takes about as long as to fill it. So it only goes back once the program has
// made many times as much in small pieces. Then even one that needs it again loses little.
void Heap::returnMemory(size_t used) {
  mostUsed_ = std::max(mostUsed_, used);
  if (mostUsed_ < kLeastToReturn || nextCollection_ >= mostUsed_ / 4) {
    madeSince_ = 0;
    return;
  }
  madeSince_ += nextCollection_ - used_.bytes;
  if (madeSince_ / kTimesAsMuch < mostUsed_) return;
#ifdef __GLIBC__
  malloc_trim(0);
#endif
  mostUsed_ = nextCollection_;
  madeSince_ = 0;
}

void Heap::clearMarks() {
  for (LargeHeader* large : large_) large->isMarked = false;
  for (const Space& space : spaces_) {
    for (CellBlock* block : space.blocks()) block->clearMarks();
  }
}

// Returns false if there is nothing left to do for the object.
bool Heap::setMark(Object* object) {
  switch (object->place) {
    case Object::Place::Cell: return CellBlock::of(object)->mark(object);
    case Object::Place::Large: return !std::exchange(LargeHeader::of(object)->isMarked, true);
    case Object::Place::Constant: return false;
  }
  return false;
}

void Heap::mark(Object* object) {
  if (object && setMark(object)) pending_.push_back(object);
}

void Heap::markChildren(Object* object) {
  switch (object->kind) {
    case Object::Kind::String: mark(static_cast<StringObject*>(object)->owner); break;
    case Object::Kind::Buffer: break;
    case Object::Kind::Items: break;  // the array knows what they are
    case Object::Kind::Array: {
      auto* array = static_cast<ArrayObject*>(object);
      if (array->items && !array->holdsItems()) setMark(ItemsObject::of(array->items));
      if (array->itemKind != ItemKind::Ref) break;
      for (int64_t i = 0; i < array->size; ++i) mark(array->items[i].asRef());
      break;
    }
    case Object::Kind::Struct: {
      auto* instance = static_cast<StructObject*>(object);
      for (uint8_t field : instance->type->refFields) mark(instance->fields()[field].asRef());
      break;
    }
    case Object::Kind::Closure: {
      auto* closure = static_cast<ClosureObject*>(object);
      for (int64_t i = 0; i < closure->shape->count; ++i) {
        if (closure->shape->isRef[i]) mark(closure->captures()[i].asRef());
      }
      break;
    }
    case Object::Kind::Cell: {
      auto* cell = static_cast<CellObject*>(object);
      if (cell->itemKind == ItemKind::Ref) mark(cell->value.asRef());
      break;
    }
  }
}

// Frees the large objects without a mark, and counts what is left. The free cells are
// only found when they are needed, see Space::nextRun().
void Heap::sweep() {
  used_ = {};
  std::vector<LargeHeader*> kept;
  for (LargeHeader* large : large_) {
    if (!large->isMarked) {
      std::free(large);
      continue;
    }
    large->index = static_cast<uint32_t>(kept.size());
    kept.push_back(large);
    used_.bytes += large->bytes;
    ++used_.objects;
  }
  large_ = std::move(kept);
  for (int i = 0; i < kCellSizes; ++i) {
    runs_[i] = {};
    spaces_[i].restart(pool_);
    for (const CellBlock* block : spaces_[i].blocks()) {
      used_.bytes += block->markedCells() * spaces_[i].cellSize();
      used_.objects += block->markedCells();
    }
  }
}

}  // namespace loonie
