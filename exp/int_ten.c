#include <stdio.h>
#include <stdlib.h>
__attribute__((noinline)) static long total(const long* values, long n) {
  long sum = 0;
  for (long i = 0; i < n; i++) sum += values[i];
  return sum;
}
int main(int argc, char** argv) {
  (void)argv;
  long n = 10 + argc - 1;
  long* values = malloc(n * sizeof *values);
  for (long i = 0; i < n; i++) values[i] = 3;
  long sum = 0;
  for (long round = 0; round < 8000000; round++) { sum += total(values, n); values[round % 10] += 1; }
  printf("%ld\n", sum);
}
