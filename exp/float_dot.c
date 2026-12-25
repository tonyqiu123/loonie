#include <stdio.h>
#include <stdlib.h>
__attribute__((noinline)) static double dot(const double* a, const double* b, long n) {
  double sum = 0;
  for (long i = 0; i < n; i++) sum += a[i] * b[i];
  return sum;
}
int main(void) {
  long n = 2000;
  double *a = malloc(n * sizeof *a), *b = malloc(n * sizeof *b);
  for (long i = 0; i < n; i++) { a[i] = (double)(i * 37 % 1001); b[i] = (double)(i * 7919 % 100003) / 8.0; }
  double sum = 0;
  for (long round = 0; round < 15000; round++) { sum += dot(a, b, n); a[round % 2000] += 1.0; }
  printf("%.17g\n", sum);
}
