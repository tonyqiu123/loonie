#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
int main() {
  long n = 300, seed = 3;
  double **a = malloc(n * 8), sum = 0;
  for (long i = 0; i < n; i++) {
    a[i] = calloc(n, 8);
    for (long j = 0; j < n; j++) { seed = (seed * 1103515245 + 12345) & 2147483647; a[i][j] = (seed >> 10) % 1000; }
    a[i][i] += 100000;
  }
  for (long k = 0; k < n; k++)
    for (long i = k + 1; i < n; i++) {
      double factor = a[i][k] / a[k][k];
      a[i][k] = factor;
      for (long j = k + 1; j < n; j++) a[i][j] -= factor * a[k][j];
    }
  for (long i = 0; i < n; i++) sum += a[i][i];
  printf("%ld\n", (long)sum);
}
