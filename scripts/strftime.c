// Every flag, width, modifier and letter of strftime and wcsftime. Linux prints the same:
// cc scripts/strftime.c. Left out is what this library does in its own way: the + flag of POSIX,
// zeros in front of the year for a width of %F, four digits for every %z, and %#Eb and %#Eh copied
// as they are, where glibc copies them in upper case.
#define _GNU_SOURCE
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <wchar.h>

enum { ROOM = 200, STACK = 8192, LAST_LETTER = 126 };

static const char *const flags[] = {"", "-", "_", "0", "^", "#", "_^", "-0", "0_", "^#", "#0^"};
static const char *const widths[] = {"", "1", "5", "14"};
static const char *const modifiers[] = {"", "E", "O"};
#define COUNT(list) (sizeof(list) / sizeof(list)[0])

static int is_own_way(const char *flag, const char *width, const char *modifier, int letter) {
  if (letter == '+') return 1;
  if (letter == 'F') return *width && !strpbrk(flag, "-_0");
  if (letter == 'b' || letter == 'h') return *modifier == 'E' && strchr(flag, '#');
  return letter == 'z' && (*flag || *width);
}

// Bytes that are no NUL where strftime and wcsftime put each conversion.
static __attribute__((noinline)) void fill_stack(void) {
  volatile char bytes[STACK];
  for (size_t i = 0; i < sizeof bytes; i++) bytes[i] = 'x';
}

static void show(const char *format, const struct tm *time) {
  char text[ROOM] = "";
  fill_stack();
  size_t length = strftime(text, sizeof text, format, time);
  printf("%s=%zu<%s>\n", format, length, text);
}

static void show_wide(const char *format, const struct tm *time) {
  wchar_t wide_format[ROOM], wide[ROOM] = L"";
  char text[ROOM] = "";
  mbstowcs(wide_format, format, ROOM);
  fill_stack();
  size_t length = wcsftime(wide, ROOM, wide_format, time);
  wcstombs(text, wide, sizeof text);
  printf("wide %s=%zu<%s>\n", format, length, text);
}

static void show_letter(const char *flag, const char *width, const char *modifier, int letter,
                        const struct tm *time) {
  char format[ROOM];
  if (is_own_way(flag, width, modifier, letter)) return;
  snprintf(format, sizeof format, "%%%s%s%s%c.", flag, width, modifier, letter);
  show(format, time);
  // glibc's wide %Z takes no notice of the flags.
  if (letter != 'Z' || !*flag) show_wide(format, time);
}

static void show_letters(const char *flag, const char *width, const struct tm *time) {
  for (size_t m = 0; m < COUNT(modifiers); m++) {
    for (int letter = 1; letter <= LAST_LETTER; letter++) {
      show_letter(flag, width, modifiers[m], letter, time);
    }
  }
}

static void show_all(time_t seconds) {
  struct tm time;
  localtime_r(&seconds, &time);
  for (size_t f = 0; f < COUNT(flags); f++) {
    for (size_t w = 0; w < COUNT(widths); w++) show_letters(flags[f], widths[w], &time);
  }
}

// 0 is the answer for a buffer that is too small, and only for that.
static void show_rooms(const char *format, const struct tm *time) {
  for (size_t room = 0; room < 30; room++) {
    char text[30];
    size_t length = strftime(text, room, format, time);
    printf("%s in %zu: %zu %s\n", format, room, length, length ? text : "");
  }
}

int main(void) {
  static const char *const ends[] = {"%", "a%", "%%%", "%-", "%_5", "%E", "%05O", "%5%", "%E%", "%:z", "%é", "%k%l%P%q"};
  // A short conversion after longer ones.
  static const char *const rows[] = {"%Y %P", "%F %P", "%c %P", "%c %k", "%c %l", "%c %-k%-l%P", "%c %#P", "%c %5P", "%A %P %Z %P"};
  static const char *const long_ones[] = {"%k:%q", "%20k", "%", "%Eq%P", "%c"};
  static const time_t times[] = {
      1767229509,  // Thursday, 2026-01-01 03:05:09 in this zone
      1798714800,  // noon and midnight of other days
      1798758000,
      1782864000,
  };
  setenv("TZ", "ABC-2", 1);
  tzset();
  for (size_t i = 0; i < COUNT(times); i++) show_all(times[i]);

  struct tm time;
  localtime_r(&times[0], &time);
  for (size_t i = 0; i < COUNT(ends); i++) show(ends[i], &time);
  for (size_t i = 0; i < COUNT(rows); i++) {
    show(rows[i], &time);
    show_wide(rows[i], &time);
  }
  for (size_t i = 0; i < COUNT(long_ones); i++) show_rooms(long_ones[i], &time);
  return 0;
}
