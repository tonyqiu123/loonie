// Turns around the front of every permutation until a 0 is in front: short loops over short arrays.
#include <stdio.h>
#include <stdlib.h>

long fannkuch(long n) {
  long *next = calloc(n, 8), *perm = calloc(n, 8), *count = calloc(n, 8);
  for (long i = 0; i < n; i++) next[i] = i;
  long most = 0, sum = 0, r = n, number = 0;
  while (r <= n) {
    while (r != 1) { count[r - 1] = r; r--; }
    for (long i = 0; i < n; i++) perm[i] = next[i];
    long flips = 0;
    while (perm[0] != 0) {
      long low = 0, high = perm[0];
      while (low < high) {
        long t = perm[low]; perm[low] = perm[high]; perm[high] = t;
        low++; high--;
      }
      flips++;
    }
    if (flips > most) most = flips;
    if (number % 2 == 0) sum += flips; else sum -= flips;
    while (1) {
      if (r == n) return sum * 1000 + most;
      long first = next[0];
      for (long i = 0; i < r; i++) next[i] = next[i + 1];
      next[r] = first;
      count[r]--;
      if (count[r] > 0) break;
      r++;
    }
    number++;
  }
  return 0;
}
int main() { printf("%ld\n", fannkuch(10)); }
