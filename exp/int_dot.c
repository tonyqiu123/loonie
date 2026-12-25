#include <stdio.h>
#include <stdlib.h>
__attribute__((noinline)) static long dot(const long* a, const long* b, long n) {
  long sum = 0;
  for (long i = 0; i < n; i++) sum += a[i] * b[i];
  return sum;
}
int main(void) {
  long n = 2000;
  long *a = malloc(n * sizeof *a), *b = malloc(n * sizeof *b);
  for (long i = 0; i < n; i++) { a[i] = i * 37 % 1001; b[i] = i * 7919 % 100003; }
  long sum = 0;
  for (long round = 0; round < 40000; round++) { sum += dot(a, b, n); a[round % 2000] += 1; }
  printf("%ld\n", sum);
}
