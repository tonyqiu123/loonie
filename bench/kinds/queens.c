// In how many ways 14 queens fit on a board: recursion and single bits.
#include <stdio.h>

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
int main() { printf("%ld\n", place((1 << 14) - 1, 0, 0, 0)); }
