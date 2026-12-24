// Sieve of Eratosthenes: tight integer loops over one big array.
#include <inttypes.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>

static int64_t countPrimes(int64_t limit) {
  bool* isPrime = malloc((limit + 1) * sizeof(bool));
  for (int64_t i = 0; i <= limit; i++) isPrime[i] = true;
  int64_t count = 0;
  for (int64_t i = 2; i <= limit; i++) {
    if (!isPrime[i]) continue;
    count++;
    for (int64_t multiple = i * i; multiple <= limit; multiple += i) isPrime[multiple] = false;
  }
  free(isPrime);
  return count;
}

int main(int argc, char** argv) {
  printf("%" PRId64 "\n", countPrimes(argc > 1 ? atoi(argv[1]) : 10000000));
}
