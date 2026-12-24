// The virtual machine: runs bytecode with a register stack and a frame stack.
#pragma once

#include <memory>
#include <ostream>
#include <stdexcept>
#include <string>
#include <vector>

#include "bytecode.h"
#include "heap.h"

namespace loonie {

// A run-time error with the calls that led to it, innermost first.
class RuntimeError : public std::runtime_error {
 public:
  struct Entry {
    std::string function;
    std::shared_ptr<const Source> source;
    Loc loc;
  };

  RuntimeError(const std::string& message, std::vector<Entry> trace)
      : std::runtime_error(message), trace(std::move(trace)) {}

  std::string format() const;

  std::vector<Entry> trace;
};

class VM {
 public:
  VM(const Program& program, std::ostream& out, Heap::Options heapOptions);

  // Runs a compiled script. Globals survive, so a REPL can call this again.
  void run(const Proto& script);

  const Heap::Stats& heapStats() const { return heap_.stats(); }

 private:
  static constexpr size_t kStackSize = 1 << 18;  // values
  static constexpr size_t kMaxFrames = 10000;

  struct Frame {
    const Proto* proto;
    ClosureObject* closure;  // null for a direct call
    const Instr* pc;         // up to date only while another function runs, or on an error
    Value* registers;
    Reg result;              // the caller's register for the return value
  };

  struct Global {
    Value value;
    bool initialized = false;
  };

  void execute();
  void markRoots();
  std::vector<RuntimeError::Entry> stackTrace() const;

  const Program& program_;
  std::ostream& out_;
  std::unique_ptr<Value[]> stack_;
  std::vector<Frame> frames_;
  size_t frameCount_ = 0;
  std::vector<Global> globals_;
  Heap heap_;
};

}  // namespace loonie
