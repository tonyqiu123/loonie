// The product of two matrices, written down in the usual way, with one array for each row.
#include <stdio.h>
#include <stdlib.h>

static double* newRow(long n) {
  double* row = malloc(n * sizeof *row);
  for (long j = 0; j < n; j++) row[j] = 0;
  return row;
}

static double** multiply(double** a, double** b, long n) {
  double** c = malloc(n * sizeof *c);
  for (long i = 0; i < n; i++) {
    double* row = newRow(n);
    for (long k = 0; k < n; k++) {
      for (long j = 0; j < n; j++) row[j] += a[i][k] * b[k][j];
    }
    c[i] = row;
  }
  return c;
}

int main(void) {
  long n = 200;
  double** a = malloc(n * sizeof *a);
  for (long i = 0; i < n; i++) {
    a[i] = newRow(n);
    for (long j = 0; j < n; j++) a[i][j] = (double)((i * j) % 7) / 7.0;
  }
  double sum = 0;
  for (long round = 0; round < 8; round++) {
    double** c = multiply(a, a, n);
    sum += c[round][n - 1 - round];
    for (long i = 0; i < n; i++) free(c[i]);
    free(c);
  }
  printf("%.17g\n", sum);
}
