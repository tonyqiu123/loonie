// The greatest common divisor of many pairs of numbers: nothing but remainders.
#include <stdio.h>

long gcd(long a, long b) { while (b != 0) { long t = a % b; a = b; b = t; } return a; }
int main() {
  long sum = 0;
  for (long a = 1; a < 1500; a++) for (long b = 1; b < 1500; b++) sum += gcd(a, b);
  printf("%ld\n", sum);
}
