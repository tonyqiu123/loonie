#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
int main() {
  long size = 400, inside = 0, steps = 0;
  for (long row = 0; row < size; row++)
    for (long column = 0; column < size; column++) {
      double cr = 2.0 * column / size - 1.5, ci = 2.0 * row / size - 1.0, zr = 0, zi = 0;
      long i = 0;
      while (i < 100 && zr * zr + zi * zi <= 4.0) {
        double t = zr * zr - zi * zi + cr;
        zi = 2.0 * zr * zi + ci;
        zr = t;
        i++;
      }
      steps += i;
      if (i == 100) inside++;
    }
  printf("%ld %ld\n", inside, steps);
}
