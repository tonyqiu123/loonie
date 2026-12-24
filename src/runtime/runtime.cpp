// The functions that compiled programs call, and their main().
#include <algorithm>
#include <charconv>
#include <chrono>

#include "runtime/objects.h"
#include "runtime/output.h"
#include "runtime/stack.h"
#include "runtime/tables.h"
#include "runtime/trace.h"
#include "runtime_error.h"
#include "value.h"

using namespace loonie;

#define LOONIE_FAIL(text) runtime::fail(text, __builtin_frame_address(0))

extern "C" {

void loonie_print_int(int64_t value) {
  char text[24];
  char* end = std::to_chars(text, text + sizeof text, value).ptr;
  runtime::write({text, static_cast<size_t>(end - text)});
}

void loonie_print_float(double value) { runtime::write(floatToString(value)); }
void loonie_print_bool(int64_t value) { runtime::write(value ? "true" : "false"); }

void loonie_print_char(int64_t value) {
  char c = static_cast<char>(value);
  runtime::write({&c, 1});
}

double loonie_clock() {
  auto now = std::chrono::steady_clock::now().time_since_epoch();
  return std::chrono::duration<double>(now).count();
}

void loonie_fail_zero() { LOONIE_FAIL(message::kDivisionByZero); }
void loonie_fail_fits(double value) { LOONIE_FAIL(message::floatTooBig(value)); }
void loonie_fail_char(int64_t value) { LOONIE_FAIL(message::badChar(value)); }
void loonie_fail_index(int64_t index, int64_t length) {
  LOONIE_FAIL(message::badIndex(index, length, "an array"));
}
void loonie_fail_string_index(int64_t index, int64_t length) {
  LOONIE_FAIL(message::badIndex(index, length, "a string"));
}
void loonie_fail_empty() { LOONIE_FAIL(message::kPopFromEmpty); }
void loonie_fail_read_nil() { LOONIE_FAIL(message::kReadNil); }
void loonie_fail_write_nil() { LOONIE_FAIL(message::kWriteNil); }
void loonie_fail_global(int64_t index) {
  LOONIE_FAIL(message::usedTooEarly(loonie_global_records[index].name));
}
void loonie_fail_global_set(int64_t index) {
  LOONIE_FAIL(message::assignedTooEarly(loonie_global_records[index].name));
}

}  // extern "C"

namespace {
int argumentCount;
char** firstArgument;
}  // namespace

std::vector<std::string> runtime::programArguments() {
  return {firstArgument, firstArgument + argumentCount};
}

int main(int argc, char** argv) {
  argumentCount = std::max(argc - 1, 0);
  firstArgument = argv + 1;
  runtime::startHeap();
  runtime::runOnOwnStack(loonie_main);
  runtime::flush();
  return 0;
}
