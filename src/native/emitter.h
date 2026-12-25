// What the emitters for all processors have in common: labels, the layout of the stack
// frame, and the order of blocks and jumps.
#pragma once

#include <format>
#include <string>
#include <utility>
#include <vector>

#include "ir/ir.h"
#include "native/mir.h"

namespace loonie::native {

class Emitter {
 public:
  Emitter(const MFunction& function, const Target& target);
  virtual ~Emitter() = default;

  // The whole function. Call it once.
  std::vector<ir::Line> run();

 protected:
  // Everything except jumps, branches, guards and the labels behind calls.
  virtual void emit(const MInstr& instr) = 0;
  // Writes one instruction that does the work of both. Returns false if there is none.
  virtual bool emitJoined(const MInstr&, const MInstr&) { return false; }
  virtual void prologue() = 0;   // makes the frame
  virtual void linkFrame() = 0;  // saves the frame pointer and sets the new one
  virtual void jumpTo(const std::string& label) = 0;
  // Compares and jumps if `cond` holds.
  virtual void branchIf(Cond cond, const MInstr& instr, const std::string& label) = 0;
  // Takes a cell from the current run, or jumps to `empty` if there is none left.
  virtual void allocate(const MInstr& instr, const std::string& empty) = 0;
  // Puts the arguments of the failed guard in place and calls its function.
  virtual void fail(const MInstr& guard) = 0;

  template <typename... Args>
  void line(std::format_string<Args...> text, Args&&... args) {
    lines_.push_back({"  " + std::format(text, std::forward<Args>(args)...), from_.loc,
                      from_.inlinedAt, frame_});
  }
  void label(const std::string& name) { lines_.push_back({name + ":"}); }
  std::string newLabel() { return local("skip", labels_++); }

  // From high to low addresses:
  //
  //   arguments that did not fit in registers (in the caller's frame)
  //   return address, caller's frame pointer   <- frame pointer
  //   saved registers
  //   stack slots
  //   arguments for calls                      <- stack pointer
  int64_t slotOffset(int64_t slot) const { return (function_.outgoingWords + slot) * 8; }
  int64_t savedOffset(size_t i) const { return slotOffset(function_.slotCount) + 8 * i; }

  const MFunction& function_;
  const Target& target_;
  std::vector<Reg> saved_;  // the registers that this function has to keep for its caller
  int64_t frameBytes_ = 0;  // below the frame pointer
  // A function that calls nothing and keeps nothing on the stack does without a frame.
  // If one of its guards fails, it makes one before it calls the runtime, which needs
  // the frames for the stack trace. It is the same with the blocks in front of the frame.
  bool hasFrame_ = false;
  // What there is of it at this point. The emitters keep it up to date.
  ir::Frame frame_ = ir::Frame::None;

 private:
  std::string local(std::string_view kind, int number) const;
  std::string blockLabel(int block) const { return local("block", block); }
  bool makesFrame(int block) const;
  bool isOnlyJump(int block) const;
  void findJumpTargets();
  bool isSkipped(int block) const { return block != 0 && finalTarget_[block] != block; }
  void jump(int block);
  void emitAny(const MInstr& instr);
  void emitColdParts();

  std::vector<ir::Line> lines_;
  Position from_ = {kNoLoc, -1};  // of the lines that are being written
  std::vector<int> finalTarget_;
  int next_ = 0;  // the block that comes right behind the current one
  int labels_ = 0;
  // These have a part that rarely runs. It comes behind the function.
  std::vector<std::pair<const MInstr*, ir::Frame>> guards_;  // with the frame at that point
  std::vector<const MInstr*> allocations_;
};

}  // namespace loonie::native
