// Compiled code does not check for stack overflow, so calls stay cheap. Instead, the
// pages at the end of the stack are protected. Touching them raises a signal, and
// the signal handler reports the error.
//
//   low addresses                                                 high addresses
//   | red zone, never usable | yellow zone, protected at first | stack ... <- start |
//
// If compiled code runs into a zone, the program stops with an error. If a function
// of this library does, it could be holding a lock or be half way through a change, so
// it must be allowed to finish. The yellow zone is opened for it. Compiled code that
// goes on calling then reaches the red zone.
#include "runtime/stack.h"

#include <pthread.h>
#include <signal.h>
#include <sys/mman.h>
#include <sys/ucontext.h>
#include <unistd.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>

#include "runtime/tables.h"
#include "runtime/trace.h"
#include "runtime_error.h"

namespace loonie::runtime {
namespace {

constexpr size_t kZone = 256 << 10;
constexpr size_t kStack = 64 << 20;
constexpr size_t kHandlerStack = 256 << 10;

char* region = nullptr;  // red zone, yellow zone, stack

// The registers at the moment of the signal.
struct State {
  uintptr_t pc, frame;
  // The place that called a function which has not made its frame yet, or 0.
  uintptr_t caller = 0;
};

#if defined(__x86_64__)
State stateOf(const ucontext_t& context) {
#if defined(__APPLE__)
  const auto& registers = context.uc_mcontext->__ss;
  State state = {registers.__rip, registers.__rbp};
  uintptr_t top = registers.__rsp;
#else
  const auto& registers = context.uc_mcontext.gregs;
  State state = {static_cast<uintptr_t>(registers[REG_RIP]),
                 static_cast<uintptr_t>(registers[REG_RBP])};
  uintptr_t top = registers[REG_RSP];
#endif
  const auto* code = reinterpret_cast<const uint8_t*>(state.pc);
  // Either the call itself fails, when it pushes the return address, or the instruction
  // that starts the frame of the callee, `push rbp`.
  if (code[0] == 0x55) state.caller = *reinterpret_cast<const uintptr_t*>(top);
  if (code[0] == 0xe8) state.caller = state.pc + 5;                     // call function
  if (code[0] == 0xff) state.caller = state.pc + 2;                     // call register
  if (code[0] == 0x41 && code[1] == 0xff) state.caller = state.pc + 3;  // the same, r8 to r15
  return state;
}
#else
State stateOf(const ucontext_t& context) {
#if defined(__APPLE__)
  const auto& registers = context.uc_mcontext->__ss;
  State state = {registers.__pc, registers.__fp};
  uintptr_t link = registers.__lr;
#else
  const auto& registers = context.uc_mcontext;
  State state = {registers.pc, registers.regs[29]};
  uintptr_t link = registers.regs[30];
#endif
  // This starts the frame of a function: stp x29, x30, [sp, #-16]!
  if (*reinterpret_cast<const uint32_t*>(state.pc) == 0xa9bf7bfd) state.caller = link;
  return state;
}
#endif

bool isCompiled(uintptr_t pc) {
  auto start = reinterpret_cast<uintptr_t>(loonie_text);
  auto end = reinterpret_cast<uintptr_t>(&loonie_text_end);
  return pc >= start && pc < end;
}

void onFault(int signal, siginfo_t* info, void* context) {
  auto* address = static_cast<char*>(info->si_addr);
  if (address < region || address >= region + 2 * kZone) {
    // Not the stack: a bug in the compiler. Let the system report the crash.
    ::signal(signal, SIG_DFL);
    return;
  }
  State state = stateOf(*static_cast<ucontext_t*>(context));
  if (!isCompiled(state.pc)) {
    if (address >= region + kZone) {
      mprotect(region + kZone, kZone, PROT_READ | PROT_WRITE);
      return;  // and try again
    }
    static constexpr char kText[] = "runtime error: stack overflow\n";
    [[maybe_unused]] ssize_t ignored = ::write(STDERR_FILENO, kText, sizeof kText - 1);
    std::_Exit(70);
  }
  auto* frame = reinterpret_cast<const void*>(state.frame);
  if (state.caller) fail(message::kStackOverflow, frame, state.caller);
  fail(message::kStackOverflow, frame);
}

void* start(void* body) {
  // The handler needs a stack that is not full.
  stack_t handlerStack = {};
  stack_t before;
  handlerStack.ss_sp = std::malloc(kHandlerStack);
  handlerStack.ss_size = kHandlerStack;
  sigaltstack(&handlerStack, &before);
  reinterpret_cast<void (*)()>(body)();
  // AddressSanitizer has one of its own and expects to find it again.
  sigaltstack(&before, nullptr);
  std::free(handlerStack.ss_sp);
  return nullptr;
}

[[noreturn]] void giveUp(const char* what) {
  std::perror(what);
  std::_Exit(71);
}

}  // namespace

void runOnOwnStack(void (*body)()) {
  void* memory = mmap(nullptr, 2 * kZone + kStack, PROT_READ | PROT_WRITE,
                      MAP_PRIVATE | MAP_ANON | MAP_NORESERVE, -1, 0);
  if (memory == MAP_FAILED) giveUp("mmap");
  region = static_cast<char*>(memory);
  mprotect(region, 2 * kZone, PROT_NONE);

  struct sigaction action = {};
  action.sa_sigaction = onFault;
  action.sa_flags = SA_SIGINFO | SA_ONSTACK;
  sigaction(SIGSEGV, &action, nullptr);
  sigaction(SIGBUS, &action, nullptr);  // what macOS sends for a protected page

  pthread_attr_t attributes;
  pthread_attr_init(&attributes);
  pthread_attr_setstack(&attributes, region, 2 * kZone + kStack);
  pthread_t thread;
  if (pthread_create(&thread, &attributes, start, reinterpret_cast<void*>(body)) != 0) {
    giveUp("pthread_create");
  }
  pthread_join(thread, nullptr);
}

}  // namespace loonie::runtime
