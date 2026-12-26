// A matrix with few items times a vector: every item is somewhere else in memory.
#include <stdio.h>
#include <stdlib.h>

// Loonie rounds after every operation. By default clang joins a multiplication and an addition
// into one step on arm64.
#pragma STDC FP_CONTRACT OFF

int main() {
  long n = 20000, each = 16, seed = 17;
  long *columns = calloc(n * each, 8), *starts = calloc(n + 1, 8);
  double *values = calloc(n * each, 8), *x = calloc(n, 8), *y = calloc(n, 8), sum = 0;
  for (long i = 0; i < n; i++) {
    starts[i + 1] = (i + 1) * each;
    for (long k = i * each; k < (i + 1) * each; k++) {
      seed = (seed * 1103515245 + 12345) & 2147483647;
      columns[k] = (seed >> 8) % n;
      values[k] = ((seed >> 5) % 100) / 792.0;
    }
  }
  for (long i = 0; i < n; i++) x[i] = 1;
  for (long round = 0; round < 240; round++) {
    for (long i = 0; i < n; i++) {
      double s = 0;
      for (long k = starts[i]; k < starts[i + 1]; k++) s += values[k] * x[columns[k]];
      y[i] = s;
    }
    double* t = x; x = y; y = t;
  }
  for (long i = 0; i < n; i++) sum += x[i];
  printf("%ld\n", (long)(sum * 1000));
}
