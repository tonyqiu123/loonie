#include "blocks.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <new>
#include <utility>

namespace loonie {

CellBlock* CellBlock::create(void* memory, size_t group) {
  auto* block = static_cast<CellBlock*>(memory);
  block->markedCells_ = 1;  // the marks are not known yet, so reset() has to clear them
  block->group_ = group;
  return block;
}

void CellBlock::reset(size_t cellSize) {
  static_assert(sizeof(CellBlock) <= kFirstCell);
  cellSize_ = cellSize;
  end_ = begin() + (kBytes - kFirstCell) / cellSize * cellSize;
  clearMarks();
}

void CellBlock::clearMarks() {
  if (markedCells_ > 0) std::memset(marks_, 0, sizeof marks_);
  markedCells_ = 0;
}

Run CellBlock::nextRun(char* from) {
  if (markedCells_ == 0) return {from, end_};
  while (from < end_ && isMarked(from)) from += cellSize_;
  char* to = from;
  while (to < end_ && !isMarked(to)) to += cellSize_;
  return {from, to};
}

CellBlock* BlockPool::take(size_t cellSize) {
  if (empty_.empty()) grow();
  CellBlock* block = empty_.back();
  empty_.pop_back();
  block->reset(cellSize);
  return block;
}

void BlockPool::grow() {
  size_t group = size_ < kLargestGroup ? 1 : kLargestGroup;
  size_t bytes = group * CellBlock::kBytes;
  void* memory = std::aligned_alloc(bytes, bytes);
  if (!memory) throw std::bad_alloc();
  useHugePages(memory, bytes);
  // The first one is taken first.
  for (size_t i = group; i-- > 0;) {
    char* start = static_cast<char*>(memory) + i * CellBlock::kBytes;
    empty_.push_back(CellBlock::create(start, group));
  }
  size_ += group;
}

void BlockPool::shrink(size_t keep) {
  if (empty_.size() <= keep) return;
  size_t spare = empty_.size() - keep;
  // From high to low addresses, so the blocks of a group are next to each other.
  std::ranges::sort(empty_, std::greater());
  std::vector<CellBlock*> kept;
  for (size_t i = 0; i < empty_.size();) {
    // A group starts at a multiple of its size. If its first block comes that much later in the
    // list, all others are in between.
    size_t group = empty_[i]->group();
    uintptr_t address = reinterpret_cast<uintptr_t>(empty_[i]);
    auto* first = reinterpret_cast<CellBlock*>(address & ~(group * CellBlock::kBytes - 1));
    bool isComplete = i + group <= empty_.size() && empty_[i + group - 1] == first;
    if (isComplete && group <= spare) {
      std::free(first);
      size_ -= group;
      spare -= group;
      i += group;
    } else {
      kept.push_back(empty_[i++]);
    }
  }
  empty_ = std::move(kept);
}

Run Space::nextRun() {
  while (current_ < blocks_.size()) {
    CellBlock* block = blocks_[current_];
    if (block->hasRoom()) {
      Run run = block->nextRun(position_ ? position_ : block->begin());
      if (run.next < run.end) {
        position_ = run.end;
        return run;
      }
    }
    ++current_;
    position_ = nullptr;
  }
  return {};
}

void Space::restart(BlockPool& pool) {
  current_ = 0;
  position_ = nullptr;
  std::erase_if(blocks_, [&](CellBlock* block) {
    if (block->markedCells() > 0) return false;
    pool.put(block);
    return true;
  });
}

}  // namespace loonie
