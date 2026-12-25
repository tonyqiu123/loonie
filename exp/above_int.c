#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
__attribute__((noinline)) static int64_t above(const int64_t* values, int64_t n, int64_t limit) {
  int64_t count = 0;
  for (int64_t i = 0; i < n; i++) if (values[i] > limit) count++;
  return count;
}
int main(void) {
  int64_t* values = malloc(2000 * sizeof(int64_t));
  for (int64_t i = 0; i < 2000; i++) values[i] = i * 7919 % 100003;
  int64_t sum = 0;
  for (int64_t round = 0; round < 60000; round++) sum += above(values, 2000, round);
  printf("%lld\n", (long long)sum);
}
