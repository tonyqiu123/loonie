#include "native/layout.h"

#include <cstddef>

#include "heap.h"

// The objects have a base class, for which offsetof is only "conditionally supported".
// GCC and Clang do support it, and warn.
#pragma GCC diagnostic ignored "-Winvalid-offsetof"

namespace loonie::native::layout {

static_assert(sizeof(Object) == kWord);
static_assert(offsetof(Object, kind) == 0 && offsetof(Object, place) == 1 &&
              offsetof(Object, itemKind) == 2);
static_assert(offsetof(StringObject, data) == kStringData);
static_assert(offsetof(StringObject, length) == kStringLength);
static_assert(offsetof(StringObject, owner) == kStringLength + kWord);
static_assert(sizeof(StringObject) == kStringSize);
static_assert(offsetof(BufferObject, capacity) == kBufferCapacity);
static_assert(sizeof(BufferObject) == kBufferBytes);
static_assert(offsetof(ArrayObject, items) == kArrayItems);
static_assert(offsetof(ArrayObject, size) == kArraySize);
static_assert(offsetof(ArrayObject, capacity) == kArrayCapacity);
static_assert(sizeof(ArrayObject) == kArrayBehind);
static_assert(offsetof(StructObject, type) == kStructType);
static_assert(sizeof(StructObject) == kStructFields);
static_assert(offsetof(ClosureObject, code) == kClosureCode);
static_assert(offsetof(ClosureObject, shape) == kClosureShape);
static_assert(sizeof(ClosureObject) == kClosureCaptures);
static_assert(offsetof(CellObject, value) == kCellValue);

constexpr int64_t header(Object::Kind kind, Object::Place place = Object::Place::Cell) {
  return static_cast<int64_t>(kind) | static_cast<int64_t>(place) << 8;
}
static_assert(header(Object::Kind::String) == kStringHeader);
static_assert(header(Object::Kind::Array) == kArrayHeader);
static_assert(header(Object::Kind::Struct) == kStructHeader);
static_assert(header(Object::Kind::Closure) == kClosureHeader);
static_assert(header(Object::Kind::Cell) == kCellHeader);
static_assert(header(Object::Kind::String, Object::Place::Constant) == kConstant);

static_assert(offsetof(Run, next) == 0 && offsetof(Run, end) == kWord);
static_assert(sizeof(Run) == kCellStep && kCellStep == 16);
static_assert(kLargestCell == loonie::kLargestCell);

}  // namespace loonie::native::layout
