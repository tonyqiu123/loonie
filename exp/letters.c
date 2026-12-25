// The same as letters.loonie. With -DFLAT, without a jump in any loop, which helps clang.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static long spaces(const char* text, long length) {
  long n = 0;
#ifdef FLAT
  for (long i = 0; i < length; i++) n += (text[i] == ' ') | (text[i] == '\n');
#else
  for (long i = 0; i < length; i++) if (text[i] == ' ' || text[i] == '\n') n++;
#endif
  return n;
}
static long vowels(const char* text, long length) {
  long n = 0;
  for (long i = 0; i < length; i++) {
    char c = text[i];
#ifdef FLAT
    n += (c == 'a') | (c == 'e') | (c == 'i') | (c == 'o') | (c == 'u');
#else
    if (c == 'a' || c == 'e' || c == 'i' || c == 'o' || c == 'u') n++;
#endif
  }
  return n;
}
static long small(const char* text, long length) {
  long n = 0;
  for (long i = 0; i < length; i++) if (text[i] >= 'a' && text[i] <= 'z') n++;
  return n;
}
static long distance(const char* a, const char* b, long length) {
  long n = 0;
  for (long i = 0; i < length; i++) if (a[i] != b[i]) n++;
  return n;
}

int main(void) {
  char* a = malloc(1 << 20);
  long length = 0;
  for (int i = 0; i < 1130; i++) {
    length += sprintf(a + length, "the quick brown fox jumps over the lazy dog, line %d\n", i % 90 + 10);
  }
  char* b = malloc(1 << 20);
  memcpy(b, a + 1, length - 1);
  b[length - 1] = 'x';
  long sum = 0;
  for (int round = 0; round < 400; round++) {
    a[0] = 't' + round % 2 * 0;  // so that the calls stay in the loop
    sum += spaces(a, length) + vowels(a, length) * 2 + small(b, length) * 3 +
           distance(a, b, length);
  }
  printf("%ld %ld\n", length, sum);
  return 0;
}
