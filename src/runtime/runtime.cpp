// The functions that compiled programs call, and their main().
#include <charconv>
#include <chrono>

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

void loonie_print_string(const runtime::StaticString* string) {
  runtime::write({string->data, static_cast<size_t>(string->length)});
}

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

}  // extern "C"

int main() {
  runtime::runOnOwnStack(loonie_main);
  runtime::flush();
  return 0;
}
