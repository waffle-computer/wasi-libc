#define _GNU_SOURCE
#include <__macro_PAGESIZE.h>
#include <stdio.h>
#include <string.h>

#define GUARD 0x55
#define LONGEST 130

static int failures;

static void check(int ok, const char *what, size_t length, size_t from, size_t to) {
  if (ok) return;
  failures++;
  printf("%s: length %zu, source +%zu, destination +%zu\n", what, length, from, to);
}

// A string whose bytes all differ from their neighbours, include 0x80 and above, and are never 0.
static void fill(char *ptr, size_t length) {
  for (size_t i = 0; i < length; i++) ptr[i] = (char)(1 + (i * 37 + length) % 255);
  ptr[length] = 0;
}

static int only(const char *ptr, size_t size, char byte) {
  for (size_t i = 0; i < size; i++)
    if (ptr[i] != byte) return 0;
  return 1;
}

// Copy into a guarded buffer: the string arrives whole and nothing around it changes.
static void copy(const char *source, size_t length, size_t from) {
  static char buffer[LONGEST + 96] __attribute__((aligned(16)));
  for (size_t to = 0; to < 17; to++) {
    char *target = buffer + 32 + to;
    memset(buffer, GUARD, sizeof buffer);
    check(stpcpy(target, source) == target + length, "stpcpy result", length, from, to);
    check(!memcmp(target, source, length + 1), "stpcpy bytes", length, from, to);
    check(only(buffer, 32 + to, GUARD), "stpcpy wrote before", length, from, to);
    check(only(target + length + 1, buffer + sizeof buffer - target - length - 1, GUARD),
          "stpcpy wrote after", length, from, to);
    memset(buffer, GUARD, sizeof buffer);
    check(strcpy(target, source) == target, "strcpy result", length, from, to);
    check(!memcmp(target, source, length + 1), "strcpy bytes", length, from, to);
  }
}

int main(void) {
  char *const LIMIT = (char *)(__builtin_wasm_memory_size(0) * PAGESIZE);
  static char source[LONGEST + 64] __attribute__((aligned(16)));

  for (size_t length = 0; length <= LONGEST; length++) {
    for (size_t from = 1; from < 18; from++) {
      // Bytes that are not 0 before the string, and zeros and other bytes after it.
      memset(source, GUARD, sizeof source);
      fill(source + from, length);
      copy(source + from, length, from);
      memset(source, 0, sizeof source);
      fill(source + from, length);
      copy(source + from, length, from);
    }

    // The last byte of memory is the final zero of the source, then of the destination.
    char *last = LIMIT - length - 1;
    memset(LIMIT - PAGESIZE, GUARD, PAGESIZE);
    fill(last, length);
    copy(last, length, (size_t)last % 16);
    memset(source, GUARD, sizeof source);
    fill(source, length);
    memset(LIMIT - PAGESIZE, GUARD, PAGESIZE);
    check(stpcpy(last, source) == LIMIT - 1, "stpcpy to the end of memory", length, 0, 0);
    check(!memcmp(last, source, length + 1), "bytes at the end of memory", length, 0, 0);
    check(only(LIMIT - PAGESIZE, PAGESIZE - length - 1, GUARD), "wrote before the end", length, 0, 0);
  }

  return failures != 0;
}
