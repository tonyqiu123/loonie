// The way through a random maze, breadth first: jumps through three large arrays.
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>

int main() {
  long width = 1000, size = width * width, seed = 31;
  bool* isWall = calloc(size, 1);
  for (long i = 0; i < size; i++) {
    seed = (seed * 1103515245 + 12345) & 2147483647;
    long x = i % width, y = i / width;
    isWall[i] = (seed >> 16) % 10 < 3 || x == 0 || y == 0 || x == width - 1 || y == width - 1;
  }
  long start = width + 1, sides[4] = {1, -1, width, -width};
  isWall[start] = false;
  for (long round = 0; round < 4; round++) {
    long *steps = malloc(size * 8), *queue = calloc(size, 8);
    for (long i = 0; i < size; i++) steps[i] = -1;
    long head = 0, tail = 1;
    queue[0] = start;
    steps[start] = 0;
    while (head < tail) {
      long at = queue[head++];
      for (int k = 0; k < 4; k++) {
        long to = at + sides[k];
        if (!isWall[to] && steps[to] < 0) {
          steps[to] = steps[at] + 1;
          queue[tail++] = to;
        }
      }
    }
    printf("%ld %ld\n", tail, steps[queue[tail - 1]]);
    free(steps);
    free(queue);
  }
}
