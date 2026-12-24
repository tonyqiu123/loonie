#include "blocks.h"

#include <cstdlib>
#include <cstring>
#include <new>

namespace loonie {

CellBlock* CellBlock::create(size_t cellSize) {
  void* memory = std::aligned_alloc(kBytes, kBytes);
  if (!memory) throw std::bad_alloc();
  auto* block = static_cast<CellBlock*>(memory);
  block->markedCells_ = 1;  // the marks are not known yet, so reset() has to clear them
  block->reset(cellSize);
  return block;
}

void CellBlock::destroy(CellBlock* block) { std::free(block); }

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

void Space::restart(std::vector<CellBlock*>& empty) {
  current_ = 0;
  position_ = nullptr;
  std::erase_if(blocks_, [&](CellBlock* block) {
    if (block->markedCells() > 0) return false;
    empty.push_back(block);
    return true;
  });
}

}  // namespace loonie
