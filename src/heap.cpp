#include "heap.h"

#include <algorithm>
#include <format>
#include <new>

#include "bytecode.h"

namespace loonie {

// The fields behind a struct or closure need the object size to keep them aligned.
static_assert(sizeof(StructObject) % alignof(Value) == 0);
static_assert(sizeof(ClosureObject) % alignof(Value) == 0);

constexpr const char* kLimitMessage = "out of memory (the limit is 1 GiB)";

Heap::~Heap() {
  while (objects_) {
    Object* next = objects_->next;
    destroy(objects_);
    objects_ = next;
  }
}

// --- Printing ---

namespace {

// Structs can contain themselves, so printing stops at this depth.
constexpr int kMaxPrintDepth = 4;

std::string floatToString(double value) {
  std::string text = std::format("{}", value);  // the shortest text that reads back the same
  // Keep a whole float recognizable: 2.0 and not 2.
  if (text.find_first_not_of("-0123456789") == std::string::npos) text += ".0";
  return text;
}

void append(std::string& out, Value value, const Type* type, bool quoted, int depth) {
  switch (type->kind) {
    case Type::Kind::Void: break;
    case Type::Kind::Int: out += std::to_string(value.asInt()); break;
    case Type::Kind::Float: out += floatToString(value.asFloat()); break;
    case Type::Kind::Bool: out += value.asBool() ? "true" : "false"; break;
    case Type::Kind::Function: out += "<" + type->name + ">"; break;
    case Type::Kind::String: {
      const std::string& text = value.as<StringObject>()->text;
      out += quoted ? "\"" + text + "\"" : text;
      break;
    }
    case Type::Kind::Array: {
      if (depth == kMaxPrintDepth) {
        out += "[...]";
        break;
      }
      const auto& items = value.as<ArrayObject>()->items;
      out += "[";
      for (size_t i = 0; i < items.size(); ++i) {
        if (i) out += ", ";
        append(out, items[i], type->element, true, depth + 1);
      }
      out += "]";
      break;
    }
    case Type::Kind::Struct: {
      if (!value.asRef()) {
        out += "nil";
        break;
      }
      if (depth == kMaxPrintDepth) {
        out += type->name + "(...)";
        break;
      }
      Value* fields = value.as<StructObject>()->fields();
      out += type->name + "(";
      for (size_t i = 0; i < type->fields.size(); ++i) {
        out += (i ? ", " : "") + type->fields[i].name + ": ";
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

// Called before memory is taken: the only place where a collection starts.
void Heap::prepare(size_t bytes) {
  if (stress_ || stats_.bytes + bytes > nextCollection_) collect();
  if (stats_.bytes + bytes > kMaxBytes) throw OutOfMemory(kLimitMessage);
}

void Heap::add(size_t bytes) {
  stats_.bytes += bytes;
  stats_.peakBytes = std::max(stats_.peakBytes, stats_.bytes);
}

template <typename T, typename... Args>
T* Heap::create(size_t extraBytes, Args&&... args) {
  size_t bytes = sizeof(T) + extraBytes;
  T* object = new (::operator new(bytes)) T(std::forward<Args>(args)...);
  object->next = objects_;
  objects_ = object;
  add(sizeOf(object));
  return object;
}

StringObject* Heap::newString(std::string text) {
  prepare(sizeof(StringObject) + text.size());
  return create<StringObject>(0, std::move(text));
}

ArrayObject* Heap::newArray(bool itemsAreRefs) {
  prepare(sizeof(ArrayObject));
  return create<ArrayObject>(0, itemsAreRefs);
}

StructObject* Heap::newStruct(const Type* type) {
  size_t extra = type->fields.size() * sizeof(Value);
  prepare(sizeof(StructObject) + extra);
  return create<StructObject>(extra, type);
}

ClosureObject* Heap::newClosure(const Proto* proto) {
  size_t extra = proto->captures.size() * sizeof(Value);
  prepare(sizeof(ClosureObject) + extra);
  return create<ClosureObject>(extra, proto);
}

CellObject* Heap::newCell(Value value, bool isRef) {
  prepare(sizeof(CellObject));
  return create<CellObject>(0, value, isRef);
}

void Heap::push(ArrayObject* array, Value value) {
  auto& items = array->items;
  if (items.size() == items.capacity()) {
    size_t grown = std::max<size_t>(4, items.capacity() * 2);
    prepare((grown - items.capacity()) * sizeof(Value));
    size_t before = sizeOf(array);
    items.reserve(grown);
    add(sizeOf(array) - before);
  }
  items.push_back(value);
}

void Heap::fill(ArrayObject* array, Value value, size_t count) {
  // Checked first, because count * 8 could overflow.
  if (count > kMaxBytes / sizeof(Value)) throw OutOfMemory(kLimitMessage);
  prepare(count * sizeof(Value));
  size_t before = sizeOf(array);
  array->items.assign(count, value);
  add(sizeOf(array) - before);
}

size_t Heap::sizeOf(Object* object) {
  switch (object->kind) {
    case Object::Kind::String:
      return sizeof(StringObject) + static_cast<StringObject*>(object)->text.size();
    case Object::Kind::Array:
      return sizeof(ArrayObject) +
             static_cast<ArrayObject*>(object)->items.capacity() * sizeof(Value);
    case Object::Kind::Struct:
      return sizeof(StructObject) +
             static_cast<StructObject*>(object)->type->fields.size() * sizeof(Value);
    case Object::Kind::Closure:
      return sizeof(ClosureObject) +
             static_cast<ClosureObject*>(object)->proto->captures.size() * sizeof(Value);
    case Object::Kind::Cell: return sizeof(CellObject);
  }
  return 0;
}

// Objects have no virtual destructor, so the kind decides what to run.
void Heap::destroy(Object* object) {
  if (object->kind == Object::Kind::String) static_cast<StringObject*>(object)->~StringObject();
  if (object->kind == Object::Kind::Array) static_cast<ArrayObject*>(object)->~ArrayObject();
  ::operator delete(object);
}

// --- Collection ---

void Heap::collect() {
  ++stats_.collections;
  markRoots_();
  // A work list and not recursion: a long linked list would overflow the C++ stack.
  while (!pending_.empty()) {
    Object* object = pending_.back();
    pending_.pop_back();
    markChildren(object);
  }
  sweep();
  // Waiting until the heap has doubled keeps the total marking work in
  // proportion to the amount allocated.
  nextCollection_ = std::max(kFirstCollection, stats_.bytes * 2);
}

void Heap::mark(Object* object) {
  if (!object || object->marked) return;
  object->marked = true;
  pending_.push_back(object);
}

void Heap::markChildren(Object* object) {
  switch (object->kind) {
    case Object::Kind::String: break;
    case Object::Kind::Array: {
      auto* array = static_cast<ArrayObject*>(object);
      if (!array->itemsAreRefs) break;
      for (Value item : array->items) mark(item.asRef());
      break;
    }
    case Object::Kind::Struct: {
      auto* instance = static_cast<StructObject*>(object);
      for (uint8_t field : instance->type->refFields) mark(instance->fields()[field].asRef());
      break;
    }
    case Object::Kind::Closure: {
      auto* closure = static_cast<ClosureObject*>(object);
      const auto& captures = closure->proto->captures;
      for (size_t i = 0; i < captures.size(); ++i) {
        if (captures[i].isRef) mark(closure->captures()[i].asRef());
      }
      break;
    }
    case Object::Kind::Cell: {
      auto* cell = static_cast<CellObject*>(object);
      if (cell->isRef) mark(cell->value.asRef());
      break;
    }
  }
}

void Heap::sweep() {
  Object** link = &objects_;
  while (Object* object = *link) {
    if (object->marked) {
      object->marked = false;
      link = &object->next;
    } else {
      *link = object->next;
      stats_.bytes -= sizeOf(object);
      ++stats_.objectsFreed;
      destroy(object);
    }
  }
}

}  // namespace loonie
