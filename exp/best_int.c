#include <stdio.h>
#include <stdlib.h>
__attribute__((noinline)) static long largest(const long* values, long n) {
  long best = values[0];
  for (long i = 0; i < n; i++) if (values[i] > best) best = values[i];
  return best;
}
int main(void) {
  long n = 2000;
  long* values = malloc(n * sizeof *values);
  for (long i = 0; i < n; i++) values[i] = i * 7919 % 100003;
  long sum = 0;
  for (long round = 0; round < 60000; round++) { sum += largest(values, n); values[round % 2000] += 1; }
  printf("%ld\n", sum);
}
