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
int main(void) {
  int64_t *rows[64], sum = 0;
  for (int64_t i = 0; i < 64; i++) { rows[i] = ints(8 + (i & 15)); for (int64_t j = 0; j < 8 + (i & 15); j++) rows[i][j] = next() >> 12 & 1023; }
  for (int64_t round = 0; round < 3000000; round++) {
    int64_t r = round & 47, count = 8 + (r & 15);
    lower(rows[r], count, rows[r + 16], round & 63);
    rows[r][round % count] = round & 1023;
    sum = (sum * 31 + rows[r][0]) & 1048575;
  }
  printf("%lld\n", (long long)sum);
}
