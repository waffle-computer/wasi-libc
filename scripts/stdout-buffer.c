// When the text of stdout is written, for stdout-buffer.sh. Linux prints the same:
// cc scripts/stdout-buffer.c. Argument: the case. A case prints "first", writes "direct" to the
// descriptor as another program would, and prints "last". On a terminal "first" comes first,
// elsewhere it waits in the buffer.
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <wchar.h>

enum { SMALL = 200 };

static void direct(void) {
  if (write(fileno(stdout), "direct\n", 7) != 7) exit(1);
}

static void with_printf(const char *text) { printf("%s\n", text); }
static void with_puts(const char *text) { puts(text); }
static void with_putchar(const char *text) {
  while (*text) putchar(*text++);
  putchar('\n');
}
static void with_unlocked(const char *text) {
  while (*text) putc_unlocked(*text++, stdout);
  putc_unlocked('\n', stdout);
}
static void with_fwrite(const char *text) {
  fwrite(text, 1, strlen(text), stdout);
  fwrite("\n", 1, 1, stdout);
}
static void with_wprintf(const char *text) { wprintf(L"%s\n", text); }
static void with_putwchar(const char *text) {
  while (*text) putwchar(*text++);
  putwchar(L'\n');
}

static void around(void (*print)(const char *)) {
  print("first");
  direct();
  print("last");
}

static void show_mode(int mode) {
  setvbuf(stdout, NULL, mode, 0);
  around(with_printf);
}
static void line_buffered(void) { show_mode(_IOLBF); }
static void fully_buffered(void) { show_mode(_IOFBF); }
static void unbuffered(void) { show_mode(_IONBF); }

// The text that waits goes out when setvbuf takes its buffer away.
static void show_late(char *buffer, int mode, size_t size) {
  printf("first\n");
  printf("rest");
  int result = setvbuf(stdout, buffer, mode, size);
  direct();
  printf("last\n");
  direct();
  fprintf(stderr, "setvbuf %d\n", result);
}
static void late_unbuffered(void) { show_late(NULL, _IONBF, 0); }
static void late_own(void) {
  static char own[1000];
  show_late(own, _IOFBF, sizeof own);
}

// What a file has before and after fflush, when stdout goes there.
static void show_file(void) {
  char text[SMALL];
  around(with_printf);
  for (int i = 0; i < 2; i++) {
    int fd = open("text", O_RDONLY);
    ssize_t size = read(fd, text, sizeof text);
    fprintf(stderr, "file:\n%.*s", (int)size, text);
    close(fd);
    fflush(stdout);
  }
}
static void reopened(void) {
  if (!freopen("text", "w", stdout)) exit(1);
  show_file();
}
static void line_buffered_reopened(void) {
  setvbuf(stdout, NULL, _IOLBF, 0);
  reopened();
}
static void used_reopened(void) {
  printf("before\n");
  reopened();
}

static void keeps_errno(void) {
  errno = EDOM;
  printf("first ");
  int after_text = errno;
  printf("line\n");
  fprintf(stderr, "errno kept: %d %d\n", after_text == EDOM, errno == EDOM);
}

// The text fits into the buffer, so only fflush and fclose can find that it can't be written.
static void results(void) {
  int printed = printf("first\n"), put = putchar('\n'), line = puts("x"), error = ferror(stdout);
  fprintf(stderr, "printf %d, putchar %d, puts %d, error %d\n", printed, put, line >= 0, !!error);
  int flushed = fflush(stdout);
  fprintf(stderr, "fflush %d, error %d\n", flushed, !!ferror(stdout));
}
static void closes(void) {
  int printed = printf("first\n");
  int closed = fclose(stdout);
  fprintf(stderr, "printf %d, fclose %d\n", printed, closed);
}

static const struct { const char *name; void (*print)(const char *); void (*run)(void); } cases[] = {
    {"printf", with_printf, NULL}, {"puts", with_puts, NULL}, {"putchar", with_putchar, NULL},
    {"putc_unlocked", with_unlocked, NULL}, {"fwrite", with_fwrite, NULL},
    {"wprintf", with_wprintf, NULL}, {"putwchar", with_putwchar, NULL},
    {"line_buffered", NULL, line_buffered}, {"fully_buffered", NULL, fully_buffered},
    {"unbuffered", NULL, unbuffered}, {"late_unbuffered", NULL, late_unbuffered},
    {"late_own", NULL, late_own}, {"reopened", NULL, reopened},
    {"line_buffered_reopened", NULL, line_buffered_reopened}, {"used_reopened", NULL, used_reopened},
    {"keeps_errno", NULL, keeps_errno}, {"results", NULL, results}, {"closes", NULL, closes},
};

int main(int argc, char **argv) {
  for (size_t i = 0; argc == 2 && i < sizeof cases / sizeof *cases; i++) {
    if (strcmp(cases[i].name, argv[1])) continue;
    if (cases[i].run) cases[i].run();
    else around(cases[i].print);
    return 0;
  }
  return 1;
}
