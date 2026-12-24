// Tables that the compiler puts into every program for the runtime: which source
// line belongs to which return address, and where the references are.
#pragma once

#include <cstdint>

namespace loonie::runtime {

// One entry for every call and every failing check in the program, in the order of
// their addresses inside each function. Assembly writes these, so the layout is fixed.
struct CallSite {
  uint32_t returnOffset;  // from loonie_text
  int32_t function;       // index into loonie_functions
  int32_t line, column, length;
  int32_t inlinedAt;      // index into loonie_inline_sites, or -1
  int32_t stackMap;       // index into loonie_stack_maps, or -1
};
static_assert(sizeof(CallSite) == 28);

// A call that the compiler replaced by the body of the callee.
struct InlineSite {
  int32_t callee;                // index into loonie_functions, for the name
  int32_t line, column, length;  // where the call was
  int32_t parent;                // the inline site that the call itself was in, or -1
};
static_assert(sizeof(InlineSite) == 20);

// A string constant. The same layout as a string on the heap.
struct StaticString {
  void* next;
  uint64_t header;
  const char* data;
  int64_t length;
  void* owner;
};

}  // namespace loonie::runtime

extern "C" {
extern const char loonie_text[];  // the first byte of the program's code
extern const char loonie_text_end;
extern const char* const loonie_functions[];
extern const loonie::runtime::CallSite loonie_call_sites[];
extern const int64_t loonie_call_site_count;
extern const loonie::runtime::InlineSite loonie_inline_sites[];
extern const int32_t loonie_stack_maps[];  // a count, then that many offsets from the frame pointer
extern const char* const loonie_source_name;
extern const char loonie_source_text[];
extern const int64_t loonie_source_length;

void loonie_main();
}
