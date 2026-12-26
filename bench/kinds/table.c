// Counts numbers in a hash table with open addressing.
#include <stdio.h>
#include <stdlib.h>

enum { slots = 65536 };
long *keys, *counts;
long slotOf(long key) {
  long i = (key * 2654435761 >> 7) & (slots - 1);
  while (keys[i] != 0 && keys[i] != key) i = (i + 1) & (slots - 1);
  return i;
}
int main() {
  keys = calloc(slots, 8); counts = calloc(slots, 8);
  long seed = 1, sum = 0;
  for (long i = 0; i < 4000000; i++) {
    seed = (seed * 1103515245 + 12345) & 2147483647;
    long key = (seed >> 9) % 30000 + 1, slot = slotOf(key);
    keys[slot] = key;
    counts[slot]++;
  }
  for (long i = 0; i < slots; i++) sum = (sum * 31 + counts[i] * keys[i]) & 1048575;
  printf("%ld\n", sum);
}
