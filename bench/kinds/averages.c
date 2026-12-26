// Two averages over the last prices, and a trade whenever they cross: float sums and branches.
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>

// Loonie rounds after every operation. By default clang joins a multiplication and an addition
// into one step on arm64.
#pragma STDC FP_CONTRACT OFF

double trade(const double* prices, long n, long s, long l) {
  double a = 0, b = 0, money = 0;
  for (long i = 0; i < l; i++) {
    if (i >= l - s) a += prices[i];
    b += prices[i];
  }
  bool held = false;
  for (long i = l; i < n; i++) {
    a = a + prices[i] - prices[i - s];
    b = b + prices[i] - prices[i - l];
    bool isAbove = a / s > b / l;
    if (isAbove && !held) { money -= prices[i]; held = true; }
    if (!isAbove && held) { money += prices[i]; held = false; }
  }
  return money;
}
int main() {
  long n = 200000, seed = 21;
  double *prices = calloc(n, 8), price = 1000, best = -1e18;
  for (long i = 0; i < n; i++) {
    seed = (seed * 1103515245 + 12345) & 2147483647;
    price += ((seed >> 12) % 201 - 100) / 100.0;
    prices[i] = price;
  }
  for (long s = 5; s < 15; s++)
    for (long l = 20; l < 30; l++) {
      double money = trade(prices, n, s, l);
      if (money > best) best = money;
    }
  printf("%ld\n", (long)(best * 100));
}
