// The CRC-32 of a long text, with a table: every step needs the result of the one before.
#include <stdio.h>
#include <stdlib.h>

static long table[256];
long crc(const char* text, long n) {
  long c = 4294967295;
  for (long i = 0; i < n; i++) c = table[(c ^ (unsigned char)text[i]) & 255] ^ (c >> 8);
  return c ^ 4294967295;
}
int main() {
  for (long i = 0; i < 256; i++) {
    long c = i;
    for (int k = 0; k < 8; k++) c = c & 1 ? 3988292384 ^ (c >> 1) : c >> 1;
    table[i] = c;
  }
  long n = 400000, sum = 0;
  char* text = malloc(n + 1);
  for (long i = 0; i < 200000; i++) {
    text[2 * i] = '0' + (i % 90 + 10) / 10;
    text[2 * i + 1] = '0' + (i % 90 + 10) % 10;
  }
  for (long i = 0; i < 100; i++) sum = (sum + crc(text, n)) & 4294967295;
  printf("%ld %ld\n", crc("123456789", 9), sum);
}
