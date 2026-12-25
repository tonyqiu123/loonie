#include <stdio.h>
#include <stdlib.h>
__attribute__((noinline)) static void add(long* total, const long* values, long n) {
  for (long i = 0; i < n; i++) total[i] += values[i];
}
__attribute__((noinline)) static void differences(long* out, const long* values, long n) {
  for (long i = 1; i < n; i++) out[i] = values[i] - values[i - 1];
}
int main(void) {
  long n = 2000;
  long *total = calloc(n, sizeof *total), *out = calloc(n, sizeof *out), *values = calloc(n, sizeof *values);
  for (long i = 0; i < n; i++) values[i] = i * 37 % 1001;
  for (long round = 0; round < 20000; round++) { add(total, values, n); differences(out, total, n); }
  printf("%ld %ld %ld\n", total[1999], out[1999], total[7]);
}
