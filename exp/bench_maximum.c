// The largest number of an array, and how many are above a limit: loops with an `if`.
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>

static int64_t largest(const int64_t* values, int64_t n) {
  int64_t best = values[0];
  for (int64_t i = 0; i < n; i++) {
    if (values[i] > best) best = values[i];
  }
  return best;
}

static int64_t countAbove(const int64_t* values, int64_t n, int64_t limit) {
  int64_t count = 0;
  for (int64_t i = 0; i < n; i++) {
    if (values[i] > limit) count++;
  }
  return count;
}

int main(int argc, char** argv) {
  int64_t rounds = argc > 1 ? atoi(argv[1]) : 60000;
  int64_t n = 2000;
  int64_t* values = malloc(n * sizeof(int64_t));
  for (int64_t i = 0; i < n; i++) values[i] = i * 7919 % 100003;
  int64_t sum = 0;
  for (int64_t round = 0; round < rounds; round++) {
    sum += largest(values, n) + countAbove(values, n, round);
    values[round % n]++;
  }
  free(values);
  printf("%" PRId64 "\n", sum);
}
