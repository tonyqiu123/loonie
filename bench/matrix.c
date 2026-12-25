// The product of two matrices, written down in the usual way: float loops over two arrays.
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

// Loonie and Python round after every operation. By default clang joins a multiplication
// and an addition into one step on arm64, which changes the last digits.
#pragma STDC FP_CONTRACT OFF

static double* newRow(int64_t n) {
  double* row = malloc(n * sizeof(double));
  for (int64_t j = 0; j < n; j++) row[j] = 0.0;
  return row;
}

static double** multiply(double** a, double** b, int64_t n) {
  double** product = malloc(n * sizeof(double*));
  for (int64_t i = 0; i < n; i++) {
    double* row = newRow(n);
    for (int64_t k = 0; k < n; k++) {
      for (int64_t j = 0; j < n; j++) row[j] = row[j] + a[i][k] * b[k][j];
    }
    product[i] = row;
  }
  return product;
}

static double** example(int64_t n) {
  double** matrix = malloc(n * sizeof(double*));
  for (int64_t i = 0; i < n; i++) {
    matrix[i] = newRow(n);
    for (int64_t j = 0; j < n; j++) matrix[i][j] = (double)(i * j % 7) / 7.0;
  }
  return matrix;
}

static void freeMatrix(double** matrix, int64_t n) {
  for (int64_t i = 0; i < n; i++) free(matrix[i]);
  free(matrix);
}

int main(int argc, char** argv) {
  int64_t n = argc > 1 ? atoi(argv[1]) : 300;
  double** matrix = example(n);
  double sum = 0.0;
  for (int64_t round = 0; round < 6; round++) {
    double** product = multiply(matrix, matrix, n);
    sum = sum + product[round + 1][n - 1 - round];
    freeMatrix(product, n);
  }
  freeMatrix(matrix, n);
  printf("%.17g\n", sum);
}
