// Errors of compiled programs: finding out where the program is, and stopping it.
#pragma once

#include <cstdint>
#include <string>

#include "runtime/tables.h"

namespace loonie::runtime {

// Every compiled function, and every function of this library, starts its frame with
// the caller's frame pointer and the return address.
struct FrameRecord {
  const FrameRecord* caller;
  uintptr_t returnAddress;
};

// The table entry for a return address, or null if compiled code did not make the call.
const CallSite* findSite(uintptr_t returnAddress);

// Walks up the stack from `frame`, a frame of this library. Calls `body(site, frame)`
// for every active call that compiled code has made, with the frame of the caller.
template <typename F>
void forEachCall(const void* frame, F body) {
  bool found = false;
  for (auto* record = static_cast<const FrameRecord*>(frame); record; record = record->caller) {
    const CallSite* site = findSite(record->returnAddress);
    // Frames of this library come first, and at the end those that started the program.
    if (!site && found) return;
    if (!site) continue;
    found = true;
    body(*site, reinterpret_cast<const char*>(record->caller));
  }
}

// Prints the error with a stack trace and ends the program with exit code 70. `frame`
// is the frame of a function that compiled code has called.
[[noreturn]] void fail(const std::string& message, const void* frame);

// The same, when the innermost call has not made a frame yet. `returnAddress` is
// where it would return to.
[[noreturn]] void fail(const std::string& message, const void* frame, uintptr_t returnAddress);

}  // namespace loonie::runtime
