// The shortest way between all pairs of cities (Floyd and Warshall): a minimum in the inner loop.
#include <stdio.h>
#include <stdlib.h>

int main() {
  long n = 260, seed = 3, sum = 0;
  for (long round = 0; round < 5; round++) {
    long** d = malloc(n * 8);
    for (long i = 0; i < n; i++) {
      d[i] = calloc(n, 8);
      for (long j = 0; j < n; j++) {
        seed = (seed * 1103515245 + 12345) & 2147483647;
        d[i][j] = (seed >> 10) % 10000 + 1;
      }
      d[i][i] = 0;
    }
    for (long k = 0; k < n; k++)
      for (long i = 0; i < n; i++) {
        long through = d[i][k];
        for (long j = 0; j < n; j++) {
          long length = through + d[k][j];
          if (length < d[i][j]) d[i][j] = length;
        }
      }
    for (long i = 0; i < n; i++) {
      for (long j = 0; j < n; j++) sum += d[i][j];
      free(d[i]);
    }
    free(d);
  }
  printf("%ld\n", sum);
}
