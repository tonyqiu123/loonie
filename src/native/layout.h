// Where the fields of heap objects are, for the code that compiled programs use to
// read and write them. layout.cpp checks these numbers against heap.h.
#pragma once

#include <cstdint>

namespace loonie::native::layout {

constexpr int64_t kWord = 8;

constexpr int64_t kStringData = 16;
constexpr int64_t kStringLength = 24;

constexpr int64_t kArrayItems = 16;
constexpr int64_t kArraySize = 24;
constexpr int64_t kArrayCapacity = 32;

constexpr int64_t kStructFields = 24;

constexpr int64_t kClosureCode = 16;
constexpr int64_t kClosureCaptures = 32;

constexpr int64_t kCellValue = 16;

// Object::kind, marked and itemsAreRefs as one word, for objects in the data section.
// They count as marked for good, so the collector never looks at them.
constexpr int64_t kStaticString = 0x0100;
constexpr int64_t kStaticClosure = 0x0104;

// The runtime keeps each shared top-level variable in two words.
constexpr int64_t kGlobalSize = 16;
constexpr int64_t kGlobalValue = 0;
constexpr int64_t kGlobalIsSet = 8;

}  // namespace loonie::native::layout
