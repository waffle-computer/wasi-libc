// What becomes of input that a stream has read ahead, for unread-input.sh. Linux prints the same:
// cc scripts/unread-input.c. Argument: what to do with stdin, which is a pipe with the lines of
// write_lines. Some cases write "text" in the current folder.
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#ifdef __GLIBC__
#include <gnu/libc-version.h>
#endif
#include <locale.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <wchar.h>

enum { LINES = 5, SMALL = 100 };

static void next(FILE *file) {
  char line[SMALL];
  char *got = fgets(line, sizeof line, file);
  printf("  next: %s", got ? got : "nothing\n");
}

static void write_lines(FILE *file) {
  for (int i = 0; i < LINES; i++) fprintf(file, "%d: \u00e4\u20ac\n", i);
}

static FILE *open_text(void) {
  FILE *file = fopen("text", "r");
  if (!file) { perror("text"); exit(1); }
  return file;
}

static void flush_one(void) {
  next(stdin);
  printf("  fflush: %d\n", fflush(stdin));
  next(stdin);
  printf("  fflush twice: %d %d\n", fflush(stdin), fflush(stdin));
  next(stdin);
}

static void flush_all(void) {
  next(stdin);
  printf("  fflush(NULL): %d\n", fflush(NULL));
  next(stdin);
}

static void flush_wide(void) {
  for (int i = 0; i < 3; i++) {
    wchar_t line[SMALL];
    printf("  next: %ls", fgetws(line, SMALL, stdin) ? line : L"nothing\n");
    printf("  fflush: %d\n", fflush(stdin));
  }
}

static void seek(void) {
  next(stdin);
  int moved = fseek(stdin, 0, SEEK_CUR);
  printf("  fseek: %d %d\n", moved, errno == ESPIPE);
  next(stdin);
}

// The new file must not begin with the old input.
static void reopen(void) {
  fclose(fopen("text", "w"));
  next(stdin);
  printf("  freopen: %d\n", freopen("text", "r", stdin) == stdin);
  next(stdin);
}

// The next file can get the number of the closed stdin. Nothing may move it then.
static void close_it(void) {
  next(stdin);
  printf("  fclose: %d\n", fclose(stdin));
  int fd = open("text", O_RDWR | O_CREAT | O_TRUNC, 0644);
  printf("  write: %zd\n", write(fd, "0123456789", 10));
  printf("  fflush(NULL): %d\n", fflush(NULL));
  printf("  file at %ld\n", (long)lseek(fd, 0, SEEK_CUR));
}

static ssize_t read_cookie(void *cookie, char *bytes, size_t size) {
  const char **text = cookie;
  size_t length = strnlen(*text, size);
  memcpy(bytes, *text, length);
  *text += length;
  return length;
}
static int fail_seek(void *cookie, off_t *offset, int whence) {
  (void)cookie, (void)offset, (void)whence;
  errno = EIO;
  return -1;
}

// Where a file stands after fflush. glibc does the same since 2.42, so an older one isn't compared.
static void check_position(FILE *file, long wanted) {
#ifdef __wasm__
  long position = lseek(fileno(file), 0, SEEK_CUR);
  if (position != wanted) printf("  file at %ld, not %ld\n", position, wanted);
#else
  (void)file, (void)wanted;
#endif
}

static void files(void) {
  FILE *file = fopen("text", "w");
  write_lines(file);
  fclose(file);
  file = open_text();
  next(file);
  long first = ftell(file);
  printf("  fflush(NULL): %d\n", fflush(NULL));
  check_position(file, first);
  next(file);
  long second = ftell(file);
  ungetc('x', file);
  printf("  ungetc, fflush: %d\n", fflush(file));
  check_position(file, second - 1);
  fclose(file);

  const char *text = "one\ntwo\n";
  file = fopencookie(&text, "r", (cookie_io_functions_t){.read = read_cookie, .seek = fail_seek});
  next(file);
  int flushed = fflush(file);
  printf("  failed seek, fflush: %d %d\n", flushed, errno == EIO);
  next(file);
  ungetc('\n', file);
  printf("  failed seek, fclose: %d\n", fclose(file));
}

static void flush_pushed(FILE *file, int count, const char *characters) {
  for (int i = 0; i < count; i++) getc(file);
  for (const char *c = characters; *c; c++) ungetc(*c, file);
  errno = 0;
  int flushed = fflush(file);
  const char *error = errno == EINVAL ? "EINVAL" : "another error";
  printf("  read %d, push %s, fflush: %s\n", count, characters, flushed ? error : "0");
}

static off_t cookie_at;
static ssize_t read_at(void *text, char *bytes, size_t size) {
  size_t length = strnlen((char *)text + cookie_at, size);
  memcpy(bytes, (char *)text + cookie_at, length);
  cookie_at += length;
  return length;
}
static int seek_at(void *text, off_t *offset, int whence) {
  (void)text;
  off_t at = *offset + (whence == SEEK_CUR ? cookie_at : 0);
  if (at < 0) { errno = EINVAL; return -1; }
  *offset = cookie_at = at;
  return 0;
}

// Before the start of a file a character has no position, so fflush fails. It drops the character.
static void pushed(void) {
  FILE *file = fopen("text", "w");
  write_lines(file);
  fclose(file);
  file = open_text();
  flush_pushed(file, 0, "x");
  check_position(file, 0);
  printf("  fflush again: %d\n", fflush(file));
  next(file);
  rewind(file);
  flush_pushed(file, 0, "xy");
  next(file);
  rewind(file);
  ungetc('x', file);
  printf("  fflush(NULL): %d\n", fflush(NULL));
  next(file);
  fclose(file);

  puts("  memory");
  char text[] = "one\ntwo\n";
  file = fmemopen(text, sizeof text - 1, "r");
  flush_pushed(file, 0, "x");
  next(file);
  fclose(file);

  puts("  a cookie");
  file = fopencookie(text, "r", (cookie_io_functions_t){.read = read_at, .seek = seek_at});
  flush_pushed(file, 0, "x");
  next(file);
  fclose(file);

  puts("  write next");
  file = fopen("text", "r+");
  flush_pushed(file, 0, "x");
  fputs("new", file);
  fclose(file);
  file = open_text();
  next(file);
  fclose(file);

  puts("  a character that was read stays");
  file = open_text();
  getc(file);
  printf("  read n, fflush: %d\n", fflush(file));
  flush_pushed(file, 0, "n");
  next(file);
  fclose(file);
}

// The same for a pipe without a buffer.
static void unbuffered(void) {
  setvbuf(stdin, NULL, _IONBF, 0);
  flush_pushed(stdin, 1, "0");
  next(stdin);
}

// At the end of an empty file nothing was read, whatever the program's own buffer held before.
static void old_buffer(void) {
  static char buffer[BUFSIZ];
  fclose(fopen("text", "w"));
  for (const char *old = "ab"; *old; old++) {
    memset(buffer, *old, sizeof buffer);
    FILE *file = fopen("text", "r");
    setvbuf(file, buffer, _IOFBF, sizeof buffer);
    flush_pushed(file, 1, "a");
    next(file);
    fclose(file);
  }
}

static int fail_twice(void *cookie, off_t *offset, int whence) {
  static int calls;
  (void)cookie, (void)offset, (void)whence;
  errno = calls++ ? EIO : EINVAL;
  return -1;
}

// Here glibc drops the characters and this library keeps them, because one of them may have been read.
static void kept(void) {
  FILE *file = fopen("text", "w");
  write_lines(file);
  fclose(file);
  file = open_text();
  flush_pushed(file, 1, "xy");
  next(file);
  fclose(file);

  puts("  ungetwc");
  file = open_text();
  ungetwc(L'x', file);
  printf("  fflush: %d\n", fflush(file));
  printf("  next: %c\n", (int)getwc(file));
  fclose(file);

  puts("  stdin, a pipe");
  flush_pushed(stdin, 0, "x");
  next(stdin);

  puts("  memory");
  char text[] = "abc\n";
  file = fmemopen(text, sizeof text - 1, "r");
  flush_pushed(file, 1, "ax");
  next(file);
  fclose(file);

  puts("  a cookie, which fails with another error the second time");
  const char *left = text;
  file = fopencookie(&left, "r", (cookie_io_functions_t){.read = read_cookie, .seek = fail_twice});
  flush_pushed(file, 0, "x");
  next(file);
  fclose(file);
}

static const struct { const char *name; void (*run)(void); } cases[] = {
    {"flush_one", flush_one}, {"flush_all", flush_all}, {"flush_wide", flush_wide}, {"seek", seek},
    {"reopen", reopen}, {"close_it", close_it}, {"files", files},
    {"unbuffered", unbuffered}, {"pushed", pushed}, {"old_buffer", old_buffer}, {"kept", kept},
};

int main(int argc, char **argv) {
  setlocale(LC_ALL, "C.UTF-8");
  if (argc == 1) { write_lines(stdout); return 0; }
#ifdef __GLIBC__
  if (!strcmp(argv[1], "version")) { puts(gnu_get_libc_version()); return 0; }
#endif
  for (size_t i = 0; i < sizeof cases / sizeof *cases; i++) {
    if (strcmp(cases[i].name, argv[1])) continue;
    printf("%s\n", argv[1]);
    cases[i].run();
    return 0;
  }
  return 1;
}
