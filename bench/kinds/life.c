// Conway's game of life: eight neighbors for every cell.
#include <stdio.h>
#include <stdlib.h>

int main() {
  long size = 300, seed = 9, alive = 0;
  long *cells = calloc(size * size, 8), *next = calloc(size * size, 8);
  for (long i = 0; i < size * size; i++) {
    seed = (seed * 1103515245 + 12345) & 2147483647;
    if ((seed >> 16) % 3 == 0) cells[i] = 1;
  }
  for (long round = 0; round < 180; round++) {
    for (long y = 1; y < size - 1; y++)
      for (long x = 1; x < size - 1; x++) {
        long i = y * size + x;
        long n = cells[i - size - 1] + cells[i - size] + cells[i - size + 1] + cells[i - 1]
          + cells[i + 1] + cells[i + size - 1] + cells[i + size] + cells[i + size + 1];
        if (n == 3 || (n == 2 && cells[i] == 1)) next[i] = 1; else next[i] = 0;
      }
    long* t = cells; cells = next; next = t;
  }
  for (long i = 0; i < size * size; i++) alive += cells[i];
  printf("%ld\n", alive);
}
