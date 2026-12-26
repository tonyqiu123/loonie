#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
static int64_t *ints(int64_t n) { return calloc(n, sizeof(int64_t)); }
__attribute__((noinline)) static void lower(int64_t *best, int64_t count, const int64_t *from, int64_t step) {
  for (int64_t i = 0; i < count; i++) {
    int64_t x = from[i] + step;
    if (x < best[i]) best[i] = x;
  }
}
static int64_t x = 5;
static int64_t next(void) { return x = (x * 1103515245 + 12345) & 2147483647; }
__attribute__((noinline)) static void raise(int64_t *best, int64_t count, const int64_t *from, int64_t step) {
  for (int64_t i = 0; i < count; i++) {
    int64_t x = from[i] - step;
    if (best[i] < x) best[i] = x;
  }
}
int main(void) {
  int64_t n = 20000, *best = ints(n), *a = ints(n), *b = ints(n), sum = 0;
  for (int64_t i = 0; i < n; i++) { a[i] = next() >> 12 & 1023; b[i] = next() >> 12 & 1023; }
  for (int64_t round = 0; round < 600; round++) { lower(best, n, a, round & 63); raise(best, n, b, round & 31); }
  for (int64_t i = 0; i < n; i++) sum = (sum * 31 + best[i]) & 1048575;
  printf("%lld\n", (long long)sum);
}
