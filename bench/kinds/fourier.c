// The fast Fourier transform: float loops with growing steps through two arrays.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>

// Loonie rounds after every operation. By default clang joins a multiplication and an addition
// into one step on arm64.
#pragma STDC FP_CONTRACT OFF

void transform(double* re, double* im, long n) {
  long j = 0;
  for (long i = 1; i < n; i++) {
    long bit = n >> 1;
    while ((j & bit) != 0) { j ^= bit; bit >>= 1; }
    j ^= bit;
    if (i < j) {
      double t = re[i]; re[i] = re[j]; re[j] = t;
      double u = im[i]; im[i] = im[j]; im[j] = u;
    }
  }
  double c = -1, s = 0;
  for (long size = 2; size <= n; size *= 2) {
    long half = size >> 1;
    for (long start = 0; start < n; start += size) {
      double wr = 1, wi = 0;
      for (long k = start; k < start + half; k++) {
        double xr = re[k + half] * wr - im[k + half] * wi;
        double xi = re[k + half] * wi + im[k + half] * wr;
        re[k + half] = re[k] - xr; im[k + half] = im[k] - xi;
        re[k] += xr; im[k] += xi;
        double t = wr * c - wi * s;
        wi = wr * s + wi * c;
        wr = t;
      }
    }
    s = sqrt((1 - c) / 2);
    c = sqrt((1 + c) / 2);
  }
}
int main() {
  long n = 32768;
  double *re = calloc(n, 8), *im = calloc(n, 8), sum = 0;
  for (long round = 0; round < 60; round++) {
    for (long i = 0; i < n; i++) { re[i] = i * 7919 % 1000; im[i] = 0; }
    transform(re, im, n);
    sum += re[round + 1] + im[round + 1];
  }
  printf("%ld %ld\n", (long)re[0], (long)sum);
}
