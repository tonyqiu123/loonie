// How many changes turn one text into another: three tests in every round of the inner loop.
#include <stdio.h>
#include <stdlib.h>

long distance(const char* a, const char* b, long n, long m) {
  long *last = calloc(m + 1, 8), *row = calloc(m + 1, 8);
  for (long j = 0; j <= m; j++) last[j] = j;
  for (long i = 0; i < n; i++) {
    row[0] = i + 1;
    for (long j = 0; j < m; j++) {
      long best = last[j];
      if (a[i] != b[j]) best++;
      if (last[j + 1] + 1 < best) best = last[j + 1] + 1;
      if (row[j] + 1 < best) best = row[j] + 1;
      row[j + 1] = best;
    }
    long* t = last; last = row; row = t;
  }
  return last[m];
}
char* text(long length, long start) {
  char* out = malloc(length + 1);
  long seed = start;
  for (long i = 0; i < length; i++) {
    seed = (seed * 1103515245 + 12345) & 2147483647;
    out[i] = '0' + (seed >> 16) % 4;
  }
  return out;
}
int main() { printf("%ld\n", distance(text(7000, 1), text(7000, 2), 7000, 7000)); }
