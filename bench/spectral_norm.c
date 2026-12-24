// Spectral norm of an infinite matrix: float math, arrays and small calls.
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

// Loonie and Python round after every operation. By default clang joins a multiplication
// and an addition into one step on arm64, which changes the last digits.
#pragma STDC FP_CONTRACT OFF

static double element(int64_t i, int64_t j) {
  return 1.0 / (double)((i + j) * (i + j + 1) / 2 + i + 1);
}

static void multiply(const double* v, double* out, int64_t n) {
  for (int64_t i = 0; i < n; i++) {
    double sum = 0.0;
    for (int64_t j = 0; j < n; j++) sum = sum + element(i, j) * v[j];
    out[i] = sum;
  }
}

static void multiplyTransposed(const double* v, double* out, int64_t n) {
  for (int64_t i = 0; i < n; i++) {
    double sum = 0.0;
    for (int64_t j = 0; j < n; j++) sum = sum + element(j, i) * v[j];
    out[i] = sum;
  }
}

static double spectralNorm(int64_t n) {
  double* u = malloc(n * sizeof(double));
  double* v = malloc(n * sizeof(double));
  double* scratch = malloc(n * sizeof(double));
  for (int64_t i = 0; i < n; i++) u[i] = 1.0;
  for (int round = 0; round < 10; round++) {
    multiply(u, scratch, n);
    multiplyTransposed(scratch, v, n);
    multiply(v, scratch, n);
    multiplyTransposed(scratch, u, n);
  }
  double vBv = 0.0;
  double vv = 0.0;
  for (int64_t i = 0; i < n; i++) {
    vBv = vBv + u[i] * v[i];
    vv = vv + v[i] * v[i];
  }
  free(u);
  free(v);
  free(scratch);
  return sqrt(vBv / vv);
}

int main(int argc, char** argv) {
  printf("%.17g\n", spectralNorm(argc > 1 ? atoi(argv[1]) : 1200));
}
