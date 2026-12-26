// The best value of things that fit into a knapsack: one long loop that runs backwards.
#include <stdio.h>
#include <stdlib.h>

int main() {
  long room = 100000, *best = calloc(room + 1, 8), seed = 7;
  for (long item = 0; item < 1200; item++) {
    seed = (seed * 1103515245 + 12345) & 2147483647;
    long weight = (seed >> 8) % 900 + 50, value = (seed >> 4) % 1000 + 1;
    for (long i = room; i >= weight; i--) {
      long with = best[i - weight] + value;
      if (with > best[i]) best[i] = with;
    }
  }
  printf("%ld\n", best[room]);
}
