#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
long place(long all, long columns, long left, long right) {
  if (columns == all) return 1;
  long count = 0, free = all & ~(columns | left | right);
  while (free != 0) {
    long bit = free & -free;
    free ^= bit;
    count += place(all, columns | bit, (left | bit) << 1, (right | bit) >> 1);
  }
  return count;
}
int main() { printf("%ld\n", place((1 << 12) - 1, 0, 0, 0)); }
