// Prices to returns, a moving average of three, and a portfolio, over arrays that fit the cache.
#include <stdio.h>
#include <stdlib.h>

static void returns(double* out, const double* prices, long n) {
  for (long i = 0; i < n; i++) out[i] = (prices[i + 1] - prices[i]) / prices[i];
}
static void smooth(double* out, const double* prices, long n) {
  for (long i = 1; i < n - 1; i++) out[i] = (prices[i - 1] + prices[i] + prices[i + 1]) / 3.0;
}
static void add(double* total, const double* values, double weight, long n) {
  for (long i = 0; i < n; i++) total[i] = total[i] + weight * values[i];
}

int main(int argc, char** argv) {
  (void)argv;
  long n = 1999 + argc;  // 2000, but the compiler must not know
  double* prices = malloc((n + 1) * sizeof *prices);
  double* out = malloc(n * sizeof *out);
  double* total = malloc(n * sizeof *total);
  for (long i = 0; i < n; i++) {
    prices[i] = 100.0 + (double)(i * 37 % 101) / 10.0;
    out[i] = 0;
    total[i] = 0;
  }
  prices[n] = 104.0;
  for (int round = 0; round < 3000; round++) {
    returns(out, prices, n);
    add(total, out, 0.25, n);
    smooth(out, prices, n);
    add(total, out, 0.001, n);
  }
  printf("%.17g %.17g %.17g\n", total[0], total[n / 2], total[n - 1]);
}
