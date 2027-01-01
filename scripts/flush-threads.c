// Flushing all streams in a program with two threads, for flush-threads.sh. Linux prints the same:
// cc scripts/flush-threads.c. Argument: the case.
#define _GNU_SOURCE
#include <pthread.h>
#include <semaphore.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

enum { SMALL = 100, MILLISECOND = 1000 };

static void start(pthread_t *thread, void *(*run)(void *)) {
  if (pthread_create(thread, NULL, run, NULL)) { fputs("no thread\n", stderr); _exit(1); }
}

static void *read_answer(void *line) {
  static char text[SMALL];
  (void)line;
  return fgets(text, sizeof text, stdin);
}

// Returns when the other thread waits for input. It holds the lock of stdin then.
static void start_reader(pthread_t *reader) {
  start(reader, read_answer);
  while (!ftrylockfile(stdin)) {
    funlockfile(stdin);
    usleep(MILLISECOND);
  }
}

// The answer comes only after the question, so the question must not wait for stdin.
static void ask_and_flush(void) {
  pthread_t reader;
  void *answer;
  start_reader(&reader);
  printf("Ready\nContinue? ");
  int result = fflush(NULL);
  pthread_join(reader, &answer);
  printf("fflush(NULL): %d, answer: %s", result, answer ? (char *)answer : "nothing\n");
}

static void ask_and_exit(void) {
  pthread_t reader;
  start_reader(&reader);
  printf("Ready\nContinue? ");
  exit(0);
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
    {"ask_and_flush", ask_and_flush}, {"ask_and_exit", ask_and_exit}, {"cookie_seek", cookie_seek},
};

int main(int argc, char **argv) {
  for (size_t i = 0; i < sizeof cases / sizeof *cases && argc > 1; i++) {
    if (strcmp(cases[i].name, argv[1])) continue;
    cases[i].run();
    return 0;
  }
  return 1;
}
