// A queue that gives back the smallest number first, as a heap in an array.
#include <stdio.h>
#include <stdlib.h>

void add(long* heap, long size, long x) {
  long i = size;
  while (i > 0 && heap[(i - 1) >> 1] > x) {
    heap[i] = heap[(i - 1) >> 1];
    i = (i - 1) >> 1;
  }
  heap[i] = x;
}
long take(long* heap, long size) {
  long top = heap[0], x = heap[size - 1], i = 0;
  while (2 * i + 1 < size - 1) {
    long child = 2 * i + 1;
    if (child + 1 < size - 1 && heap[child + 1] < heap[child]) child++;
    if (heap[child] >= x) break;
    heap[i] = heap[child];
    i = child;
  }
  heap[i] = x;
  return top;
}
int main() {
  long n = 200000, *heap = calloc(n, 8), seed = 5, sum = 0;
  for (long round = 0; round < 4; round++) {
    for (long i = 0; i < n; i++) {
      seed = (seed * 1103515245 + 12345) & 2147483647;
      add(heap, i, seed);
    }
    for (long i = 0; i < n; i++) sum = (sum * 31 + take(heap, n - i)) & 1048575;
  }
  printf("%ld\n", sum);
}
