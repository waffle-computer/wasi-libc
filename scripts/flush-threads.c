// Flushing all streams in a program with two threads, for flush-threads.sh. Linux prints the same:
// cc scripts/flush-threads.c. Argument: the case. copy_and_exit needs glibc 2.41 or later: before that,
// exit did not wait for the other thread.
#define _GNU_SOURCE
#include <pthread.h>
#include <semaphore.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifndef __wasm__
#include <sys/wait.h>
#endif
#include <unistd.h>

enum { SMALL = 100, MILLISECOND = 1000, PAUSE = 100 * MILLISECOND };

static void start(pthread_t *thread, void *(*run)(void *)) {
  if (pthread_create(thread, NULL, run, NULL)) { fputs("no thread\n", stderr); _exit(1); }
}

static void *read_answer(void *line) {
  static char text[SMALL];
  (void)line;
  return fgets(text, sizeof text, stdin);
}

static void wait_until_held(FILE *stream) {
  while (!ftrylockfile(stream)) {
    funlockfile(stream);
    usleep(MILLISECOND);
  }
}

// Returns when the other thread waits for input. It holds the lock of stdin then.
static void start_reader(pthread_t *reader, void *(*run)(void *)) {
  start(reader, run);
  wait_until_held(stdin);
}

// The answer comes only after the question, so the question must not wait for stdin.
static void ask_and_flush(void) {
  pthread_t reader;
  void *answer;
  start_reader(&reader, read_answer);
  printf("Ready\nContinue? ");
  int result = fflush(NULL);
  pthread_join(reader, &answer);
  printf("fflush(NULL): %d, answer: %s", result, answer ? (char *)answer : "nothing\n");
}

static void ask_and_exit(void) {
  pthread_t reader;
  start_reader(&reader, read_answer);
  printf("Ready\nContinue? ");
  exit(0);
}

static ssize_t write_output(void *cookie, const char *bytes, size_t size) {
  (void)cookie;
  return write(STDOUT_FILENO, bytes, size);
}
static FILE *copy;

// Holds stdin to the end of the input, and needs the locks of the streams that it writes to.
static void *copy_input(void *unused) {
  (void)unused;
  flockfile(stdin);
  for (int c; (c = getc_unlocked(stdin)) != EOF;) {
    putchar(c);
    putc(c, copy);
  }
  funlockfile(stdin);
  return NULL;
}

// exit waits for the end of the input. What the other thread wrote until then goes out as well.
static void copy_and_exit(void) {
  pthread_t reader;
  copy = fopencookie(NULL, "w", (cookie_io_functions_t){.write = write_output});
  start_reader(&reader, copy_input);
  printf("Copy? ");
  exit(0);
}

// Takes stdout before it releases stdin, and then needs stdin again.
static void *read_with_stdout(void *unused) {
  flockfile(stdin);
  read_answer(unused);
  flockfile(stdout);
  funlockfile(stdin);
  usleep(PAUSE);
  char *line = read_answer(unused);
  funlockfile(stdout);
  return line;
}

// exit gets stdin during the pause and then waits for stdout.
static void answer_and_exit(void) {
  pthread_t reader;
  start_reader(&reader, read_with_stdout);
  printf("Ready\nContinue? ");
  exit(0);
}

#ifdef __wasm__
// The host of fork. It goes on as the child, where the other thread is only what was copied of it.
#include <wasi/waffle_continuation_arena.h>
int32_t __waffle_rp_signal(int32_t signal, int32_t mode) { return (void)signal, (void)mode, 0; }
int32_t __waffle_rp_fork_reserve(void) { return 0; }
int32_t __wafflify_suspend(int32_t arena, int32_t length) { return (void)arena, (void)length, WAFFLIFY_RESUMED; }
int32_t __waffle_rp_fork_resume(void) { return 0; }
static void wait_for(pid_t child) { (void)child; }
#else
static void wait_for(pid_t child) {
  int status;
  waitpid(child, &status, 0);
  _exit(WEXITSTATUS(status));
}
#endif

static FILE *held;
static void *hold_streams(void *unused) {
  flockfile(held);
  return read_answer(unused);
}

// The child has no other thread, so nobody holds stdin and the other stream there.
static void fork_child(void) {
  pthread_t reader;
  held = fopencookie(NULL, "w", (cookie_io_functions_t){.write = write_output});
  start_reader(&reader, hold_streams);
  pid_t child = fork();
  if (child) wait_for(child);
  printf("child\n");
  int result = fflush(NULL);
  fprintf(held, "fflush(NULL): %d\n", result);
  result = fclose(held);
  printf("fclose: %d\n", result);
  exit(0);
}

static ssize_t never_write(void *cookie, const char *bytes, size_t size) {
  (void)cookie, (void)bytes;
  sem_t never;
  sem_init(&never, 0, 0);
  sem_wait(&never);
  return size;
}

static void *get_character(void *unused) {
  getc(stdin);
  return unused;
}
static void *put_character(void *unused) {
  putc('x', held);
  return unused;
}
static void *try_streams(void *unused) {
  int input = ftrylockfile(stdin), output = ftrylockfile(held);
  printf("stdin: %d, output: %d\n", input, output);
  fflush(stdout);
  return unused;
}

// The main thread sees that others are inside getc and putc. In the child, a new thread finds both streams free.
static void inside_getc_and_putc(void) {
  pthread_t reader, writer, other;
  held = fopencookie(NULL, "w", (cookie_io_functions_t){.write = never_write});
  setvbuf(held, NULL, _IONBF, 0);
  start_reader(&reader, get_character);
  start(&writer, put_character);
  wait_until_held(held);
  pid_t child = fork();
  if (child) wait_for(child);
  start(&other, try_streams);
  pthread_join(other, NULL);
  _exit(0);
}

static sem_t finished;
static void *wait_for_end(void *unused) {
  (void)unused;
  while (sem_wait(&finished)) {}
  return NULL;
}

static const char *cookie_text = "one\ntwo\n";
static int seeks;
static ssize_t read_cookie(void *cookie, char *bytes, size_t size) {
  (void)cookie;
  size_t length = strnlen(cookie_text, size);
  memcpy(bytes, cookie_text, length);
  cookie_text += length;
  return length;
}
static int seek_opens_stream(void *cookie, off_t *offset, int whence) {
  (void)cookie, (void)offset, (void)whence;
  seeks++;
  fclose(fmemopen(NULL, SMALL, "w+"));
  return -1;
}

// The seek function opens a stream, which needs the list of all streams.
static void cookie_seek(void) {
  pthread_t other;
  char line[SMALL];
  sem_init(&finished, 0, 0);
  start(&other, wait_for_end);
  cookie_io_functions_t functions = {.read = read_cookie, .seek = seek_opens_stream};
  FILE *file = fopencookie(NULL, "r", functions);
  printf("line: %s", fgets(line, sizeof line, file));
  int result = fflush(NULL);
  printf("fflush(NULL): %d, seeks: %d\n", result, seeks);
  printf("line: %s", fgets(line, sizeof line, file));
  sem_post(&finished);
  pthread_join(other, NULL);
}

static const struct { const char *name; void (*run)(void); } cases[] = {
    {"ask_and_flush", ask_and_flush}, {"ask_and_exit", ask_and_exit},
    {"answer_and_exit", answer_and_exit},
    {"copy_and_exit", copy_and_exit}, {"fork_child", fork_child},
    {"inside_getc_and_putc", inside_getc_and_putc}, {"cookie_seek", cookie_seek},
};

int main(int argc, char **argv) {
  for (size_t i = 0; i < sizeof cases / sizeof *cases && argc > 1; i++) {
    if (strcmp(cases[i].name, argv[1])) continue;
    cases[i].run();
    return 0;
  }
  return 1;
}
