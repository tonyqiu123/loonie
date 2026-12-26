#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
long gcd(long a, long b) { while (b != 0) { long t = a % b; a = b; b = t; } return a; }
int main() {
  long sum = 0;
  for (long a = 1; a < 1200; a++) for (long b = 1; b < 1200; b++) sum += gcd(a, b);
  printf("%ld\n", sum);
}
