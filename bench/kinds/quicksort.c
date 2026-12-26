// Sorts random numbers: branches that nobody can guess.
#include <stdio.h>
#include <stdlib.h>

void sort(long* xs, long from, long to) {
  long low = from, high = to, pivot = xs[(from + to) >> 1];
  while (low <= high) {
    while (xs[low] < pivot) low++;
    while (xs[high] > pivot) high--;
    if (low <= high) { long t = xs[low]; xs[low] = xs[high]; xs[high] = t; low++; high--; }
  }
  if (from < high) sort(xs, from, high);
  if (low < to) sort(xs, low, to);
}
int main() {
  long n = 800000, *xs = calloc(n, 8), seed = 42, sum = 0;
  for (long i = 0; i < n; i++) { seed = (seed * 1103515245 + 12345) & 2147483647; xs[i] = seed; }
  sort(xs, 0, n - 1);
  for (long i = 0; i < n; i++) sum = (sum * 31 + xs[i]) & 1048575;
  printf("%ld\n", sum);
}
