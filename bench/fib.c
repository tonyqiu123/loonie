// Recursive Fibonacci: almost nothing but function calls.
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>

static int64_t fib(int64_t n) {
  if (n < 2) return n;
  return fib(n - 1) + fib(n - 2);
}

int main(int argc, char** argv) {
  printf("%" PRId64 "\n", fib(argc > 1 ? atoi(argv[1]) : 35));
}
