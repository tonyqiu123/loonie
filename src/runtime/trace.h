// Errors of compiled programs: finding out where the program is, and stopping it.
#pragma once

#include <cstdint>
#include <string>

namespace loonie::runtime {

// Prints the error with a stack trace and ends the program with exit code 70. `frame`
// is the frame of a function that compiled code has called.
[[noreturn]] void fail(const std::string& message, const void* frame);

// The same, when the innermost call has not made a frame yet. `returnAddress` is
// where it would return to.
[[noreturn]] void fail(const std::string& message, const void* frame, uintptr_t returnAddress);

}  // namespace loonie::runtime
