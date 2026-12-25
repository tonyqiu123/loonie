// Memory for small objects: blocks of 64 KB, each divided into cells of one size.
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include "huge_pages.h"

namespace loonie {

constexpr size_t kCellStep = 16;  // the size of every cell is a multiple of this
constexpr size_t kLargestCell = 512;
constexpr int kCellSizes = kLargestCell / kCellStep;

constexpr size_t cellSizeFor(size_t bytes) { return (bytes + kCellStep - 1) & ~(kCellStep - 1); }

// Free cells that lie next to each other. To allocate is to move `next` forward.
// Compiled programs do that without a call, see src/native/layout.h.
struct Run {
  char* next = nullptr;
  char* end = nullptr;
};

// Starts at a multiple of its size, so the address of an object leads to its block.
// The marks of the collector are here and not in the objects. So a block without any
// marks is free again, and nobody has to look at the dead objects.
class CellBlock {
 public:
  static constexpr size_t kBytes = 64 << 10;
  static size_t bytesForCells() { return kBytes - kFirstCell; }

  // An empty block in this memory. It came from the system together with others, `group` in all.
  static CellBlock* create(void* memory, size_t group);
  static CellBlock* of(const void* cell) {
    return reinterpret_cast<CellBlock*>(reinterpret_cast<uintptr_t>(cell) & ~(kBytes - 1));
  }

  size_t group() const { return group_; }

  // Makes all cells free, and gives them a new size.
  void reset(size_t cellSize);

  size_t cellSize() const { return cellSize_; }
  char* begin() { return reinterpret_cast<char*>(this) + kFirstCell; }
  char* end() { return end_; }

  bool isMarked(const void* cell) const { return marks_[markIndex(cell)] != 0; }
  // Returns false if it was marked already.
  bool mark(const void* cell) {
    uint8_t& mark = marks_[markIndex(cell)];
    if (mark) return false;
    mark = 1;
    ++markedCells_;
    return true;
  }
  void clearMarks();
  size_t markedCells() const { return markedCells_; }
  // Whether to look for free cells here. In a block that is mostly in use, they are few and
  // far between, and finding them costs more than they are worth.
  bool hasRoom() const { return markedCells_ * cellSize_ <= kBytes / 4 * 3; }

  // The first cells without a mark at or after `from`, or an empty run.
  Run nextRun(char* from);

 private:
  static constexpr size_t kMarks = kBytes / kCellStep;
  static constexpr size_t kFirstCell = cellSizeFor(kMarks + 4 * sizeof(size_t));

  static size_t markIndex(const void* cell) {
    return (reinterpret_cast<uintptr_t>(cell) & (kBytes - 1)) / kCellStep;
  }

  size_t cellSize_;
  char* end_;
  size_t markedCells_;
  size_t group_;
  uint8_t marks_[kMarks];  // one for each possible start of a cell
};

// All blocks that the heap has from the system, and among them the empty ones.
class BlockPool {
 public:
  BlockPool() = default;
  BlockPool(const BlockPool&) = delete;
  BlockPool& operator=(const BlockPool&) = delete;
  ~BlockPool() { shrink(0); }  // every block has to be back

  // An empty block with cells of this size.
  CellBlock* take(size_t cellSize);
  void put(CellBlock* block) { empty_.push_back(block); }
  // Gives empty blocks back to the system until only `keep` are left. It can be a few more,
  // because blocks that came together also go together.
  void shrink(size_t keep);

  size_t size() const { return size_; }  // with those in use

 private:
  // As many as fill a huge page. Programs that need less memory than that get one at a time.
  static constexpr size_t kLargestGroup =
      kHugePage > CellBlock::kBytes ? kHugePage / CellBlock::kBytes : 1;

  void grow();

  std::vector<CellBlock*> empty_;
  size_t size_ = 0;
};

// All blocks with cells of one size. After a collection the free cells are not looked
// for at once, but run by run as they are needed.
class Space {
 public:
  explicit Space(size_t cellSize) : cellSize_(cellSize) {}

  size_t cellSize() const { return cellSize_; }
  const std::vector<CellBlock*>& blocks() const { return blocks_; }

  void add(CellBlock* block) { blocks_.push_back(block); }
  // Free cells that have not been handed out since the last collection, or an empty run.
  Run nextRun();
  // Starts from the front. Blocks without any marks leave the space and go to the pool.
  void restart(BlockPool& pool);

 private:
  size_t cellSize_;
  std::vector<CellBlock*> blocks_;
  size_t current_ = 0;        // the block to look at next
  char* position_ = nullptr;  // in that block, or null for its start
};

}  // namespace loonie
