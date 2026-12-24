// Builds a long string one character at a time and scans it, a hundred times.
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>

typedef struct {
  char* data;
  size_t length;
  size_t capacity;
} Text;

static void append(Text* text, char c) {
  if (text->length == text->capacity) {
    text->capacity = text->capacity ? text->capacity * 2 : 16;
    text->data = realloc(text->data, text->capacity);
  }
  text->data[text->length++] = c;
}

static Text build(int64_t n) {
  const char* letters = "abcdefghij";
  Text text = {0};
  for (int64_t i = 0; i < n; i++) append(&text, letters[i % 10]);
  return text;
}

static int64_t countLetter(const Text* text, char letter) {
  int64_t count = 0;
  for (size_t i = 0; i < text->length; i++) {
    if (text->data[i] == letter) count++;
  }
  return count;
}

int main(int argc, char** argv) {
  int rounds = argc > 1 ? atoi(argv[1]) : 100;
  int64_t count = 0;
  for (int i = 0; i < rounds; i++) {
    Text text = build(1000000);
    count += countLetter(&text, 'c');
    free(text.data);
  }
  printf("%" PRId64 "\n", count);
}
