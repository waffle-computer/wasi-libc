// What a program sees of the buffers of fopen, stdin and stdout: how far a stream reads ahead, and
// where its file stands afterwards. Linux prints the same: cc scripts/stdio-buffers.c, with its own
// source as stdin. It writes "text" in the current folder.
#define _GNU_SOURCE
#include <fcntl.h>
#include <stdio.h>
#include <stdio_ext.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#ifdef __wasm__
#include <stdnoreturn.h>
#else
#include <sys/wait.h>
#endif

enum { LINES = 2000, UNGET_MOST = 8, LONG_LINE = 9000, SMALL = 100 };

static long offset(int fd) { return lseek(fd, 0, SEEK_CUR); }

// Where fclose and exit leave the file. stdio-buffers.sh links with --wrap, and libc's own last calls
// look. On Linux a child of fork exits, and its parent looks.
#ifdef __wasm__
static long closed_at;
static int left_open = -1;
int __real___close_nocancel(int);
int __wrap___close_nocancel(int fd) { closed_at = offset(fd); return __real___close_nocancel(fd); }
noreturn void __real__Exit(int);
noreturn void __wrap__Exit(int code) {
  dprintf(1, "exit: file at %ld\n", offset(left_open));
  __real__Exit(code);
}
#endif

static FILE *open_text(void) {
  FILE *file = fopen("text", "r");
  if (!file) { perror("text"); exit(1); }
  return file;
}

static void write_text(void) {
  FILE *file = fopen("text", "w");
  for (int line = 0; line < LINES; line++) fprintf(file, "%d is a line of the text\n", line);
  for (int i = 0; i < LONG_LINE; i++) putc('a' + i % 26, file);
  putc('\n', file);
  printf("write: buffer %zu, pending %d\n", __fbufsize(file), __fpending(file) > 0);
  printf("close: %d\n", fclose(file));
  file = open_text();
  fseek(file, 0, SEEK_END);
  printf("size: %ld\n", ftell(file));
  fclose(file);
}

// setvbuf without an array keeps the stream's own buffer, whatever the size says.
static void show_setvbuf(int mode, size_t size) {
  FILE *file = open_text();
  int result = setvbuf(file, NULL, mode, size), first = getc(file);
  printf("setvbuf %d %zu: %d, %c, file at %ld\n", mode, size, result, first, offset(fileno(file)));
  fclose(file);
}

// Characters go back in front of a buffer that has just been used up, and one that is still fresh.
static void show_ungetc(int before) {
  FILE *file = open_text();
  char next[SMALL] = "";
  for (int i = 0; i < before; i++) getc(file);
  for (int i = 0; i < UNGET_MOST; i++) ungetc('A' + i, file);
  printf("ungetc after %d: at %ld, ", before, ftell(file));
  printf("%s", fgets(next, sizeof next, file));
  printf("  then at %ld, file at %ld\n", ftell(file), offset(fileno(file)));
  fclose(file);
}

// fflush puts the file where the program stopped reading.
static void show_flush(int lines) {
  FILE *file = open_text();
  char line[SMALL];
  for (int i = 0; i < lines; i++) fgets(line, sizeof line, file);
  long ahead = offset(fileno(file));
  int flushed = fflush(file);
  long after = offset(fileno(file));
  fgets(line, sizeof line, file);
  printf("%d lines: file at %ld, fflush %d: %ld, next %s", lines, ahead, flushed, after, line);
  fclose(file);
}

static void show_sizes(size_t size) {
  FILE *file = open_text();
  char *bytes = malloc(size);
  unsigned sum = 0;
  size_t got, all = 0;
  while ((got = fread(bytes, 1, size, file))) {
    for (size_t i = 0; i < got; i++) sum = sum * 31 + (unsigned char)bytes[i];
    all += got;
  }
  printf("fread by %zu: %zu bytes, %08x, eof %d\n", size, all, sum, !!feof(file));
  free(bytes);
  fclose(file);
}

static void show_long_line(void) {
  FILE *file = open_text();
  char *line = NULL;
  size_t room = 0;
  ssize_t length, longest = 0;
  while ((length = getline(&line, &room, file)) > 0) if (length > longest) longest = length;
  printf("longest line: %zd\n", longest);
  free(line);
  fclose(file);
}

static void show_update(void) {
  FILE *file = fopen("text", "r+");
  char line[SMALL];
  fgets(line, sizeof line, file);
  fseek(file, 0, SEEK_CUR);
  fputs("!!", file);
  fseek(file, 0, SEEK_CUR);
  printf("after a write: %s", fgets(line, sizeof line, file));
  fclose(file);
}

static void read_lines(FILE *file, int lines) {
  char line[SMALL];
  for (int i = 0; i < lines; i++) fgets(line, sizeof line, file);
}

#ifdef __wasm__
// fclose leaves the file where the program stopped reading. So does glibc since 2.42; an older one
// leaves it behind the buffer, so this isn't compared.
static void check_fclose(int lines) {
  FILE *file = open_text();
  read_lines(file, lines);
  long stopped_at = ftell(file);
  int closed = fclose(file);
  if (!closed && closed_at == stopped_at) return;
  printf("%d lines, fclose %d: file at %ld, not %ld\n", lines, closed, closed_at, stopped_at);
}
#endif

// A file that is still open when the program ends, after every other output.
static void show_exit(int lines) {
  FILE *file = open_text();
  int fd = fileno(file);
  fflush(stdout);
#ifdef __wasm__
  left_open = fd;
#else
  if (fork()) {
    wait(NULL);
    dprintf(1, "exit: file at %ld\n", offset(fd));
    _exit(0);
  }
#endif
  read_lines(file, lines);
  exit(0);
}

int main(void) {
  static const int modes[] = {_IOFBF, _IOLBF, _IONBF};
  static const size_t sizes[] = {1, 1023, 1024, 4095, 4096, 4097, 10000};
  int first = getchar();
  printf("stdin: %d, buffer %zu\n", first != EOF, __fbufsize(stdin));
  fflush(stdout);
  printf("stdout: buffer %zu\n", __fbufsize(stdout));
  write_text();
  for (size_t i = 0; i < 3; i++) for (size_t size = 0; size <= 10000; size += 5000) show_setvbuf(modes[i], size);
  for (size_t i = 0; i < sizeof sizes / sizeof *sizes; i++) show_ungetc(sizes[i]);
  for (int lines = 1; lines < LINES; lines *= 6) show_flush(lines);
  for (size_t i = 0; i < sizeof sizes / sizeof *sizes; i++) show_sizes(sizes[i]);
  show_long_line();
  show_update();
#ifdef __wasm__
  for (int lines = 1; lines < LINES; lines *= 6) check_fclose(lines);
#endif
  show_exit(3);
}
