#include <stdio.h>
#include <stdlib.h>
__attribute__((noinline)) static long above(const double* values, const long* sizes, long length, double limit) {
  long n = 0, total = 0;
  for (long i = 0; i < length; i++) if (values[i] > limit) { n++; total += sizes[i]; }
  return total - n;
}
int main(void) {
  long n = 2000;
  double* values = malloc(n * sizeof *values);
  long* sizes = malloc(n * sizeof *sizes);
  for (long i = 0; i < n; i++) { values[i] = (double)(i * 7919 % 100003) / 100.0; sizes[i] = i % 100; }
  long sum = 0;
  for (long round = 0; round < 30000; round++) sum += above(values, sizes, n, (double)(round % 1000));
  printf("%ld\n", sum);
}
