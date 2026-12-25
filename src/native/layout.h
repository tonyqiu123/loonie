// Where the fields of heap objects are, for the code that compiled programs use to
// read and write them. layout.cpp checks these numbers against heap.h.
#pragma once

#include <cstdint>

namespace loonie::native::layout {

constexpr int64_t kWord = 8;

constexpr int64_t kStringData = 8;
constexpr int64_t kStringLength = 16;
constexpr int64_t kStringSize = 32;  // without its bytes

constexpr int64_t kBufferCapacity = 8;
constexpr int64_t kBufferBytes = 24;

constexpr int64_t kArrayItems = 8;
constexpr int64_t kArraySize = 16;
constexpr int64_t kArrayCapacity = 24;
constexpr int64_t kArrayBehind = 32;  // where a new array has its items

constexpr int64_t kStructType = 8;
constexpr int64_t kStructFields = 16;

constexpr int64_t kClosureCode = 8;
constexpr int64_t kClosureShape = 16;
constexpr int64_t kClosureCaptures = 24;

constexpr int64_t kCellValue = 8;

// Object::kind, place and itemKind as one word.
constexpr int64_t kArrayHeader = 0x000002;
constexpr int64_t kStructHeader = 0x000004;
constexpr int64_t kClosureHeader = 0x000005;
constexpr int64_t kCellHeader = 0x000006;
constexpr int64_t kItemKind = 0x010000;  // times the ItemKind
constexpr int64_t kConstant = 0x000200;  // for objects in the data section
constexpr int64_t kStringHeader = 0x000000;

// The free cells for objects of n bytes: the words `next` and `end` at `runs` plus this.
constexpr int64_t runOffset(int64_t bytes) { return (bytes - 1) / 16 * 16; }
constexpr int64_t cellSize(int64_t bytes) { return (bytes + 15) / 16 * 16; }
constexpr int64_t kLargestCell = 512;

// The runtime keeps each shared top-level variable in two words.
constexpr int64_t kGlobalSize = 16;
constexpr int64_t kGlobalValue = 0;
constexpr int64_t kGlobalIsSet = 8;

}  // namespace loonie::native::layout
