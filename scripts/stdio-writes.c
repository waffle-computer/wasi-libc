// How a stream cuts its output into writes, for stdio-writes.sh. A pipe takes up to 4,096 bytes in one
// piece and can mix more with the output of another program. Linux prints the same:
// cc scripts/stdio-writes.c. There each write is a message of its own in a socket; here the script
// links with --wrap, and the write itself is counted.
#define _GNU_SOURCE
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <string.h>
#include <sys/uio.h>
#include <unistd.h>
#ifndef __wasm__
#include <sys/socket.h>
#endif

enum { ROOM = 20000, MOST_WRITES = 400, TIMES = 4 };
static const char line[] = "a line of thirty-seven characters....\n";
static char text[ROOM], own[PIPE_BUF];
static size_t sizes[MOST_WRITES];
static int writes;

#ifdef __wasm__
static int counted = -1;
ssize_t __real___writev_nocancel(int, const struct iovec *, int);
// Wasmtime writes only the first part of each call, so this writes all of them.
ssize_t __wrap___writev_nocancel(int fd, const struct iovec *parts, int count) {
  if (fd != counted) return __real___writev_nocancel(fd, parts, count);
  size_t size = 0;
  for (int i = 0; i < count; i++) {
    if (write(fd, parts[i].iov_base, parts[i].iov_len) != (ssize_t)parts[i].iov_len) return -1;
    size += parts[i].iov_len;
  }
  if (size) sizes[writes++] = size;
  return size;
}
static FILE *start(void) {
  FILE *file = fopen("written", "w");
  counted = fileno(file);
  return file;
}
static void collect(void) { counted = -1; }
#else
static int reader;
static FILE *start(void) {
  int ends[2], room = 1 << 20;
  socketpair(AF_UNIX, SOCK_SEQPACKET, 0, ends);
  setsockopt(ends[0], SOL_SOCKET, SO_SNDBUF, &room, sizeof room);
  reader = ends[1];
  return fdopen(ends[0], "w");
}
static void collect(void) {
  static char message[1 << 16];
  ssize_t size;
  while ((size = read(reader, message, sizeof message)) > 0) sizes[writes++] = size;
  close(reader);
}
#endif

static FILE *begin(int mode, char *buffer, size_t size) {
  writes = 0;
  FILE *file = start();
  setvbuf(file, buffer, mode, size);
  return file;
}

static void end(const char *name, FILE *file) {
  int closed = fclose(file);
  collect();
  printf("%s, fclose %d:", name, closed);
  for (int i = 0; i < writes; i++) printf(" %zu", sizes[i]);
  printf("\n");
}

static void show_blocks(size_t size) {
  FILE *file = begin(_IOFBF, NULL, 0);
  char name[50];
  for (int i = 0; i < TIMES; i++) fwrite(text, 1, size, file);
  snprintf(name, sizeof name, "fwrite of %zu", size);
  end(name, file);
  file = begin(_IOFBF, NULL, 0);
  putc('x', file);
  fwrite(text, 1, size, file);
  snprintf(name, sizeof name, "putc and fwrite of %zu", size);
  end(name, file);
}

static void end_largest(const char *name, FILE *file) {
  size_t largest = 0;
  int closed = fclose(file);
  collect();
  for (int i = 0; i < writes; i++) if (sizes[i] > largest) largest = sizes[i];
  printf("%s, fclose %d: %s\n", name, closed, largest <= PIPE_BUF ? "no write is larger" : "a write is larger");
}

// musl sends short lines one by one, where glibc can join them, so only the largest write is compared.
static void show_line_buffered(void) {
  FILE *file = begin(_IOLBF, NULL, 0);
  for (int i = 0; i < 5000; i++) putc('x', file);
  fputs("\nshort\nrest", file);
  end_largest("line buffered", file);
}

static void show_unbuffered(void) {
  FILE *file = begin(_IONBF, NULL, 0);
  fputs("ab", file);
  fwrite(text, 1, 5000, file);
  fprintf(file, "%s and %d", "text", 7);
  end("unbuffered", file);
}

// musl takes 8 bytes of the array for itself, so here too.
static void show_own_page(void) {
  FILE *file = begin(_IOFBF, own, PIPE_BUF);
  for (int i = 0; i < 1000; i++) fputs(line, file);
  end_largest("own array of a page", file);
}

int main(void) {
  static const size_t blocks[] = {1000, 4095, 4096, 4097, 5000};
  memset(text, 'x', sizeof text);
  FILE *file = begin(_IOFBF, NULL, 0);
  for (int i = 0; i < 10000; i++) putc('x', file);
  end("putc", file);
  file = begin(_IOFBF, NULL, 0);
  for (int i = 0; i < 300; i++) fputs(line, file);
  end("fputs", file);
  file = begin(_IOFBF, NULL, 0);
  for (int i = 0; i < 300; i++) fprintf(file, "%d %s", i, line);
  end("fprintf", file);
  for (size_t i = 0; i < sizeof blocks / sizeof *blocks; i++) show_blocks(blocks[i]);
  show_line_buffered();
  show_unbuffered();
  show_own_page();
  return 0;
}
