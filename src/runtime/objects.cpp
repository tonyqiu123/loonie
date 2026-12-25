// The runtime functions that create objects, and the roots of the collector. The
// heap itself is the one that the VM uses.
#include "runtime/objects.h"

#include <cstdio>
#include <cstdlib>
#include <deque>
#include <format>
#include <optional>

#include "heap.h"
#include "runtime/output.h"
#include "runtime/tables.h"
#include "runtime/trace.h"
#include "runtime_error.h"
#include "types.h"

extern "C" loonie::Run loonie_runs[];

namespace loonie::runtime {
namespace {

std::optional<Heap> heap;
std::vector<Type> types;  // by the index that compiled code uses

// The roots are the shared top-level variables, and the references that the stack
// maps list for every active call.
void markRoots() {
  for (int64_t i = 0; i < loonie_global_count; ++i) {
    if (loonie_global_records[i].isRef) {
      heap->mark(reinterpret_cast<Object*>(loonie_globals[i].value));
    }
  }
  forEachCall(__builtin_frame_address(0), [](const CallSite& site, const char* frame) {
    if (site.stackMap < 0) return;
    const int32_t* map = &loonie_stack_maps[site.stackMap];
    for (int32_t i = 1; i <= map[0]; ++i) {
      heap->mark(*reinterpret_cast<Object* const*>(frame + map[i]));
    }
  });
}

Variant loadVariant(const VariantRecord& record) {
  Variant variant{.name = record.name};
  for (int32_t f = 0; f < record.fieldCount; ++f) {
    variant.payload.push_back(&types[loonie_type_fields[record.firstField + f].type]);
  }
  return variant;
}

void loadTypes() {
  types.resize(loonie_type_count);
  for (int64_t i = 0; i < loonie_type_count; ++i) {
    const TypeRecord& record = loonie_types[i];
    types[i].kind = static_cast<Type::Kind>(record.kind);
    types[i].name = record.name;
    if (record.element >= 0) types[i].element = &types[record.element];
    types[i].form = static_cast<EnumForm>(record.form);
    for (int32_t part = record.firstPart; part < record.firstPart + record.partCount; ++part) {
      if (types[i].is(Type::Kind::Enum)) {
        types[i].variants.push_back(loadVariant(loonie_type_variants[part]));
      } else {
        const FieldRecord& field = loonie_type_fields[part];
        types[i].fields.push_back({field.name, &types[field.type]});
      }
    }
  }
  for (Type& type : types) {
    for (size_t f = 0; f < type.fields.size(); ++f) {
      if (type.fields[f].type->isRef()) type.refFields.push_back(static_cast<uint8_t>(f));
    }
    loonie_type_pointers[&type - types.data()] = &type;
  }
}

}  // namespace

void startHeap() {
  loadTypes();
  Heap::Options options{.runs = loonie_runs};
  options.stress = std::getenv("LOONIE_GC_STRESS") != nullptr;
  if (const char* megabytes = std::getenv("LOONIE_MAX_HEAP")) {
    std::optional<size_t> limit = Heap::parseLimit(megabytes);
    if (!limit) {
      std::fprintf(stderr, "LOONIE_MAX_HEAP needs a number of MB, and this is none: %s\n",
                   megabytes);
      std::_Exit(64);  // like a wrong option of loonie
    }
    options.maxBytes = *limit;
  }
  heap.emplace(markRoots, options);
}

Heap& programHeap() { return *heap; }

// `frame` belongs to the runtime function that compiled code has called.
static void checkSlice(int64_t from, int64_t to, int64_t length, std::string_view what,
                       const void* frame) {
  if (from < 0 || from > to || to > length) fail(message::badSlice(from, to, length, what), frame);
}

}  // namespace loonie::runtime

using namespace loonie;
using runtime::checkSlice;
using runtime::heap;

// Runs `body`. If the heap is full, stops the program with an error at the place
// that called the runtime. No exception may pass through compiled code.
#define LOONIE_ALLOCATE(body)                                  \
  try {                                                        \
    body;                                                      \
  } catch (const OutOfMemory& error) {                         \
    runtime::fail(error.what(), __builtin_frame_address(0));   \
  }

extern "C" {

// Where compiled programs take small objects from.
Run loonie_runs[kCellSizes];

void loonie_print_string(const StringObject* string) { runtime::write(string->view()); }

void loonie_print_value(uint64_t bits, int64_t type) {
  runtime::write(toString(std::bit_cast<Value>(bits), &runtime::types[type]));
}

Object* loonie_to_string(uint64_t bits, int64_t type) {
  LOONIE_ALLOCATE(
      return heap->newString(toString(std::bit_cast<Value>(bits), &runtime::types[type])));
}

int64_t loonie_string_equal(const StringObject* a, const StringObject* b) {
  return a->view() == b->view();
}

Object* loonie_string_concat(StringObject* a, StringObject* b) {
  LOONIE_ALLOCATE(return heap->newConcat(a, b));
}

Object* loonie_string_grow(Object* owner, const char* data, int64_t length, int64_t more) {
  LOONIE_ALLOCATE(return heap->growString(owner, {data, static_cast<size_t>(length)}, more));
}

Object* loonie_string_fill(Object* owner, char* data, int64_t length, const StringObject* text) {
  text->view().copy(data + length, static_cast<size_t>(text->length));
  return owner;
}

Object* loonie_string_finish(Object* owner, const char* data, int64_t length) {
  LOONIE_ALLOCATE(return heap->finishString(owner, {data, static_cast<size_t>(length)}));
}

Object* loonie_slice_string(StringObject* whole, int64_t from, int64_t to) {
  checkSlice(from, to, whole->length, "a string", __builtin_frame_address(0));
  LOONIE_ALLOCATE(return heap->newSlice(whole, from, to));
}

Object* loonie_slice_array(ArrayObject* whole, int64_t from, int64_t to) {
  checkSlice(from, to, whole->size, "an array", __builtin_frame_address(0));
  LOONIE_ALLOCATE(return heap->newSlice(whole, from, to));
}

Object* loonie_allocate(int64_t bytes, int64_t header) {
  Object object(static_cast<Object::Kind>(header & 0xff));
  object.itemKind = static_cast<ItemKind>(header >> 16);
  LOONIE_ALLOCATE(return heap->allocate(bytes, object));
}

Object* loonie_new_array(int64_t length, int64_t itemKind) {
  LOONIE_ALLOCATE(return heap->newArray(static_cast<ItemKind>(itemKind), length));
}

Object* loonie_filled_array(uint64_t item, int64_t length, int64_t itemKind) {
  if (length < 0) {
    runtime::fail(message::negativeLength(length), __builtin_frame_address(0));
  }
  LOONIE_ALLOCATE({
    ArrayObject* array = heap->newArray(static_cast<ItemKind>(itemKind), length);
    array->setAll(std::bit_cast<Value>(item));
    return array;
  });
}

void loonie_grow_array(ArrayObject* array, int64_t expected) {
  LOONIE_ALLOCATE(heap->grow(array, expected));
}

}  // extern "C"
