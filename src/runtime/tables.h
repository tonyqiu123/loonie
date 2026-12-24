// Tables that the compiler puts into every program for the runtime: which source
// line belongs to which return address, and where the references are.
#pragma once

#include <cstdint>

namespace loonie {
struct Type;
}

namespace loonie::runtime {

// One of the files that the program comes from, for the line that an error shows.
struct SourceRecord {
  const char* name;
  const char* text;
  int64_t length;
};
struct FunctionRecord {
  const char* name;
  int64_t source;  // index into loonie_sources
};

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

// What is needed to print a value or to create a struct. The runtime makes a
// loonie::Type out of each at the start.
struct TypeRecord {
  const char* name;
  int32_t kind;        // Type::Kind
  int32_t element;     // index of the type of the items of an array, or -1
  int32_t form;        // EnumForm, for an enum
  int32_t firstPart;   // the fields of a struct, an index into loonie_type_fields, or
  int32_t partCount;   // the variants of an enum, an index into loonie_type_variants
};
static_assert(sizeof(TypeRecord) == 32);
struct FieldRecord {
  const char* name;  // null in the payload of a variant
  int64_t type;
};
struct VariantRecord {
  const char* name;
  int32_t firstField;
  int32_t fieldCount;
};

// A top-level variable that functions use.
struct Global {
  uint64_t value;
  int64_t isSet;
};
struct GlobalRecord {
  const char* name;
  int64_t isRef;
};

}  // namespace loonie::runtime

extern "C" {
extern const char loonie_text[];  // the first byte of the program's code
extern const char loonie_text_end;
extern const loonie::runtime::SourceRecord loonie_sources[];
extern const loonie::runtime::FunctionRecord loonie_functions[];
extern const loonie::runtime::CallSite loonie_call_sites[];
extern const int64_t loonie_call_site_count;
extern const loonie::runtime::InlineSite loonie_inline_sites[];
extern const int32_t loonie_stack_maps[];  // a count, then that many offsets from the frame pointer
extern const loonie::runtime::TypeRecord loonie_types[];
extern const loonie::runtime::VariantRecord loonie_type_variants[];
extern const int64_t loonie_type_count;
extern const loonie::runtime::FieldRecord loonie_type_fields[];
extern const loonie::Type* loonie_type_pointers[];  // for StructObject::type. Set at the start
extern loonie::runtime::Global loonie_globals[];
extern const loonie::runtime::GlobalRecord loonie_global_records[];
extern const int64_t loonie_global_count;

void loonie_main();
}
