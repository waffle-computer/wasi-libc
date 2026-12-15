// Real WASI threads. Exercise the same public paths with and without SjLj.
#include <limits.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#ifdef USE_SJLJ
#include <setjmp.h>
#endif

static pthread_key_t key;
static int token, passes;
static pthread_t initial;
static _Thread_local int deferred;
static int main_deferred;

static void mark(char c) {
  if (write(STDOUT_FILENO, &c, 1) != 1) _Exit(90);
}

void __waffle_signal_defer_enter(void) {
  if (deferred++) _Exit(91);
  if (pthread_equal(pthread_self(), initial)) main_deferred = 1;
}

int __waffle_signal_defer_exit(void) {
  if (--deferred) _Exit(92);
  if (pthread_equal(pthread_self(), initial)) main_deferred = 0;
  return 0;
}

static void cleanup(void *p) {
  int previous;
  if (pthread_setcancelstate(PTHREAD_CANCEL_DISABLE, &previous) ||
      previous != PTHREAD_CANCEL_DISABLE || deferred) _Exit(93);
  mark(*(char *)p);
}

static void destructor(void *p) {
  if (p != &token || pthread_getspecific(key) || deferred) _Exit(94);
  if (pthread_setspecific(key, p)) _Exit(95);
  ++passes;
}

static void *terminate(void *p) {
  char outer = 'O', inner = 'I';
  if (pthread_setspecific(key, &token)) _Exit(96);
  pthread_cleanup_push(cleanup, &outer);
  pthread_cleanup_push(cleanup, &inner);
#ifdef USE_SJLJ
  jmp_buf env;
  int value = setjmp(env);
  if (!value) longjmp(env, 42);
  if (value != 42) _Exit(97);
  mark('L');
#endif
  pthread_exit(p);
  pthread_cleanup_pop(0);
  pthread_cleanup_pop(0);
  _Exit(98);
}

static void leave(void *p) {
  mark('P');
  pthread_exit(p);
}

static void *pop_then_exit(void *p) {
  pthread_cleanup_push(leave, p);
  pthread_cleanup_pop(1);
  _Exit(99);
}

static void check_join(const pthread_attr_t *attr, void *(*entry)(void *), void *p) {
  pthread_t thread;
  void *result = &thread;
  if (pthread_create(&thread, attr, entry, p) ||
      pthread_join(thread, &result) || result != p) _Exit(10);
  mark('J');
}

static void on_exit_handler(void) {
  if (deferred || !main_deferred) _Exit(11);
  mark('A');
}

static void *last(void *p) {
  void *result;
  if (pthread_join((pthread_t)p, &result) || result != &token) _Exit(12);
  mark('D');
  pthread_exit((void *)128);
}

static void *peer(void *p) {
  void *result;
  if (pthread_join(initial, &result) || result != p || !main_deferred) _Exit(13);
  mark('M');

  // A detached thread can outlive both main and its creator.
  pthread_attr_t attr;
  pthread_t thread;
  if (pthread_attr_init(&attr) ||
      pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED) ||
      pthread_create(&thread, &attr, last, pthread_self())) _Exit(14);
  pthread_attr_destroy(&attr);
  return p;
}

int main(int argc, char **argv) {
  initial = pthread_self();
  if (argc == 2 && !strcmp(argv[1], "recursive")) {
    pthread_cleanup_push(leave, &token);
    pthread_exit(NULL);
    pthread_cleanup_pop(0);
  }
  if (argc == 2 && !strcmp(argv[1], "peers")) {
    pthread_t thread;
    if (atexit(on_exit_handler) || fputs("B", stdout) == EOF ||
        pthread_create(&thread, NULL, peer, &token)) return 1;
    char c = 'C';
    pthread_cleanup_push(cleanup, &c);
    pthread_exit(&token);
    pthread_cleanup_pop(0);
  }

  if (pthread_key_create(&key, destructor)) return 2;
  check_join(NULL, terminate, &token);
  if (passes != PTHREAD_DESTRUCTOR_ITERATIONS) return 3;
  passes = 0;
  static _Alignas(16) char stack[128 * 1024];
  pthread_attr_t attr;
  if (pthread_attr_init(&attr) || pthread_attr_setstack(&attr, stack, sizeof stack)) return 4;
  check_join(&attr, terminate, (void *)128);
  if (passes != PTHREAD_DESTRUCTOR_ITERATIONS) return 5;
  check_join(&attr, pop_then_exit, NULL);
  pthread_attr_destroy(&attr);
  return pthread_key_delete(key);
}
