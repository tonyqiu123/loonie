#include <stdio.h>
#include <stdlib.h>
__attribute__((noinline)) static long total(const long* values, long n) {
  long sum = 0;
  for (long i = 0; i < n; i++) sum += values[i];
  return sum;
}
int main(void) {
  long n = 2000;
  long* values = malloc(n * sizeof *values);
  for (long i = 0; i < n; i++) values[i] = i * 37 % 1001;
  long sum = 0;
  for (long round = 0; round < 60000; round++) { sum += total(values, n); values[round % 2000] += 1; }
  printf("%ld\n", sum);
}
