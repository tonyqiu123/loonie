#include "native/layout.h"

#include <cstddef>

#include "heap.h"

// The objects have a base class, for which offsetof is only "conditionally supported".
// GCC and Clang do support it, and warn.
#pragma GCC diagnostic ignored "-Winvalid-offsetof"

namespace loonie::native::layout {

static_assert(offsetof(StringObject, data) == kStringData);
static_assert(offsetof(StringObject, length) == kStringLength);
static_assert(offsetof(StringObject, owner) == 32);
static_assert(offsetof(ArrayObject, items) == kArrayItems);
static_assert(offsetof(ArrayObject, size) == kArraySize);
static_assert(offsetof(ArrayObject, capacity) == kArrayCapacity);
static_assert(sizeof(StructObject) == kStructFields);
static_assert(offsetof(ClosureObject, code) == kClosureCode);
static_assert(sizeof(ClosureObject) == kClosureCaptures);
static_assert(offsetof(CellObject, value) == kCellValue);
static_assert(offsetof(Object, kind) == 8 && offsetof(Object, marked) == 9);
static_assert(static_cast<int>(Object::Kind::String) == (kStaticString & 0xff));
static_assert(static_cast<int>(Object::Kind::Closure) == (kStaticClosure & 0xff));

}  // namespace loonie::native::layout
