#include <stdio.h>
#include <stdlib.h>
__attribute__((noinline)) static double range(const double* values, long n) {
  double low = values[0], high = values[0];
  for (long i = 0; i < n; i++) {
    if (values[i] < low) low = values[i];
    if (values[i] > high) high = values[i];
  }
  return high - low;
}
int main(void) {
  long n = 2000;
  double* values = malloc(n * sizeof *values);
  for (long i = 0; i < n; i++) values[i] = (double)(i * 7919 % 100003) / 100.0;
  double sum = 0;
  for (long round = 0; round < 40000; round++) { sum += range(values, n); values[round % 2000] += 1.0; }
  printf("%.17g\n", sum);
}
