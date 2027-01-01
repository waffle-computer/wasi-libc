// Runs __waffle_fork_call against scripts/fork-call-host.mts, where a child has a copy of the memory
// and an instance of its own.
#include <assert.h>
#include <errno.h>
#include <pthread.h>
#include <semaphore.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <syslog.h>
#include <time.h>
#include <unistd.h>
#include <wasi/waffle_fork_call.h>

#define TEST(name) __attribute__((__import_module__("test"), __import_name__(name)))
TEST("critical") extern int critical(void);
TEST("refuse") extern void refuse(int rc);
TEST("wait_child") extern int wait_child(pid_t pid);
TEST("copies_take") extern void copies_take(int milliseconds);

extern void __lock(volatile int *lock);
extern void __unlock(volatile int *lock);
extern volatile int __waffle_stdio_ofl_lock;
extern volatile int __waffle_syslog_lock;

enum { FAILED_IN_CHILD = 1, CHILD_STATUS = 7, HOLD_MS = 100 };
enum { LOCK_WAIT_MS = 1000, LOCK_WAIT_LIMIT_MS = 10000 };
enum { CALLERS = 8, SLOW_COPY_MS = 300, MOMENT_MS = 10 };
enum { MAIN_THREAD = 1 };

#define require(condition)                                                                         \
  do {                                                                                             \
    if (!(condition)) {                                                                            \
      dprintf(2, "%s:%d: %s (errno %d)\n", __func__, __LINE__, #condition, errno);                 \
      _exit(FAILED_IN_CHILD);                                                                      \
    }                                                                                              \
  } while (0)

static char events[64];
static pthread_mutex_t held_by_caller;

static void mark(const char *event) {
  require(critical() == 0);
  strcat(events, event);
}
static void prepare1(void) { mark("P1"); }
static void prepare2(void) { mark("P2"); }
static void parent1(void) { mark("A1"); }
static void parent2(void) { mark("A2"); }
static void child1(void) { mark("C1"); }
static void child2(void) { mark("C2"); }

static int start(int (*child)(void *), void *argument) {
  events[0] = 0;
  pid_t pid = __waffle_fork_call(child, argument);
  require(pid > 0);
  require(!strcmp(events, "P2P1A1A2"));
  return wait_child(pid);
}

static int return_status(void *argument) { return *(int *)argument; }

static int nothing(void *argument) { return 0; }

static void *add_one(void *number) {
  ++*(int *)number;
  return number;
}

static void use_every_lock(void) {
  int number = 1;
  void *result;
  pthread_t thread;
  require(!pthread_create(&thread, NULL, add_one, &number));
  require(!pthread_join(thread, &result) && result == &number && number == 2);
  char *text = malloc(100000);
  require(text);
  free(text);
  require(!fflush(NULL));
  openlog("fork-call", 0, 0);
  tzset();
}

static int signalled_thread;

// The process profile's hook, which gets the number the kernel knows a thread by.
int __waffle_thread_kill_hook(int thread, int sig) {
  signalled_thread = thread;
  return 0;
}

static int initialised = 5;
static _Thread_local int thread_local_number = 6;

struct seen {
  pthread_t self;
  int on_stack;
};

static int check_copy(void *argument) {
  struct seen *seen = argument;
  require(!strcmp(events, "P2P1C1C2"));
  require(seen->on_stack == 8 && initialised == 50 && thread_local_number == 60);
  require(pthread_equal(pthread_self(), seen->self));
  require(!pthread_kill(pthread_self(), 0) && signalled_thread == MAIN_THREAD);
  // The owner is the thread's number.
  require(!pthread_mutex_unlock(&held_by_caller));
  seen->on_stack = initialised = thread_local_number = 0;
  use_every_lock();
  require(printf("child prints\n") > 0 && !fflush(stdout));
  return CHILD_STATUS;
}

static void copies_the_caller(void) {
  struct seen seen = {pthread_self(), 8};
  initialised = 50;
  thread_local_number = 60;
  require(!pthread_mutex_lock(&held_by_caller));
  require(start(check_copy, &seen) == CHILD_STATUS);
  require(seen.on_stack == 8 && initialised == 50 && thread_local_number == 60);
  require(!pthread_mutex_unlock(&held_by_caller));
  use_every_lock();
}

static void *on_a_thread(void *test) {
  ((void (*)(void))test)();
  return NULL;
}

static void run_on_a_thread(void (*test)(void)) {
  pthread_t thread;
  require(!pthread_create(&thread, NULL, on_a_thread, (void *)test));
  require(!pthread_join(thread, NULL));
}

static int call_again(void *argument) {
  int status = CHILD_STATUS;
  require(start(return_status, &status) == CHILD_STATUS);
  use_every_lock();
  return start(return_status, argument);
}

static void again_in_the_child(void) {
  int status = 9;
  require(start(call_again, &status) == 9);
}

static int leaving_the_thread;

// The parent's work at exit is not the child's.
static void at_exit(void) { require(!leaving_the_thread); }

static int leave_the_thread(void *argument) {
  leaving_the_thread = 1;
  pthread_exit(argument);
}

static void pthread_exit_ends_the_child(void) {
  require(!atexit(at_exit));
  require(start(leave_the_thread, &initialised) == 0);
}

static pid_t nested_pid;
static int nested_errno;

static void prepare_nested(void) {
  if (nested_pid) return;
  nested_pid = __waffle_fork_call(nothing, NULL);
  nested_errno = errno;
}

static void refusals(void) {
  static const int codes[] = {EAGAIN, ENOMEM};
  for (size_t i = 0; i < sizeof codes / sizeof *codes; i++) {
    refuse(-codes[i]);
    events[0] = 0;
    require(__waffle_fork_call(nothing, NULL) == -1 && errno == codes[i]);
    require(!strcmp(events, "P2P1A1A2") && critical() == 0);
    use_every_lock();
  }
  refuse(0);
  require(start(nothing, NULL) == 0);
}

struct holder {
  volatile int *lock;
  sem_t holds, release;
  int until_released;
};

static void rest(sem_t *never_posted, int milliseconds) {
  struct timespec end;
  require(!clock_gettime(CLOCK_REALTIME, &end));
  end.tv_nsec += milliseconds * 1000000L;
  end.tv_sec += end.tv_nsec / 1000000000;
  end.tv_nsec %= 1000000000;
  require(sem_timedwait(never_posted, &end) == -1 && errno == ETIMEDOUT);
}

static void *hold(void *argument) {
  struct holder *holder = argument;
  __lock(holder->lock);
  require(!sem_post(&holder->holds));
  if (holder->until_released) {
    require(!sem_wait(&holder->release));
  } else {
    rest(&holder->release, HOLD_MS);
    // The holder may need the other locks before it gives this one back.
    int number = 1;
    pthread_t thread;
    require(!pthread_create(&thread, NULL, add_one, &number) && !pthread_join(thread, NULL));
    free(malloc(100000));
  }
  __unlock(holder->lock);
  return NULL;
}

static int64_t now_ms(void) {
  struct timespec now;
  require(!clock_gettime(CLOCK_MONOTONIC, &now));
  return now.tv_sec * 1000LL + now.tv_nsec / 1000000;
}

static void waits_for(volatile int *lock) {
  struct holder holder = {.lock = lock};
  pthread_t thread;
  require(!sem_init(&holder.holds, 0, 0) && !sem_init(&holder.release, 0, 0));
  require(!pthread_create(&thread, NULL, hold, &holder) && !sem_wait(&holder.holds));
  require(start(nothing, NULL) == 0);
  require(!pthread_join(thread, NULL));

  holder.until_released = 1;
  require(!pthread_create(&thread, NULL, hold, &holder) && !sem_wait(&holder.holds));
  events[0] = 0;
  int64_t before = now_ms();
  require(__waffle_fork_call(nothing, NULL) == -1 && errno == EAGAIN);
  int64_t waited = now_ms() - before;
  require(waited >= LOCK_WAIT_MS - 1 && waited < LOCK_WAIT_LIMIT_MS);
  require(!strcmp(events, "P2P1A1A2") && critical() == 0);
  require(!sem_post(&holder.release) && !pthread_join(thread, NULL));
  require(start(nothing, NULL) == 0);
}

struct reader {
  sem_t holds, release;
};

static void *hold_stream(void *argument) {
  struct reader *reader = argument;
  flockfile(stdin);
  require(!sem_post(&reader->holds) && !sem_wait(&reader->release));
  funlockfile(stdin);
  return NULL;
}

static int use_streams(void *argument) {
  require(!ftrylockfile(stdin));
  funlockfile(stdin);
  // The caller's own lock came along with its owner.
  require(!ftrylockfile(stderr));
  funlockfile(stderr);
  funlockfile(stderr);
  return CHILD_STATUS;
}

// Nobody in the child could release a stream that another thread of the parent held.
static void streams_of_other_threads_are_free(void) {
  struct reader reader;
  pthread_t thread;
  require(!sem_init(&reader.holds, 0, 0) && !sem_init(&reader.release, 0, 0));
  require(!pthread_create(&thread, NULL, hold_stream, &reader) && !sem_wait(&reader.holds));
  require(ftrylockfile(stdin));
  flockfile(stderr);
  require(start(use_streams, NULL) == CHILD_STATUS);
  funlockfile(stderr);
  require(ftrylockfile(stdin));
  require(!sem_post(&reader.release) && !pthread_join(thread, NULL));
}

static pthread_barrier_t all_ready;
static atomic_int callers_left = CALLERS;

// Waits for the open-file list during a copy, so it often has the list when the next caller tries.
static void *flush_for_moments(void *argument) {
  sem_t never_posted;
  require(!sem_init(&never_posted, 0, 0));
  __lock(&__waffle_stdio_ofl_lock);
  pthread_barrier_wait(&all_ready);
  while (callers_left) {
    rest(&never_posted, MOMENT_MS);
    __unlock(&__waffle_stdio_ofl_lock);
    rest(&never_posted, MOMENT_MS);
    __lock(&__waffle_stdio_ofl_lock);
  }
  __unlock(&__waffle_stdio_ofl_lock);
  return NULL;
}

static void *call_once(void *argument) {
  pthread_barrier_wait(&all_ready);
  pid_t pid = __waffle_fork_call(nothing, NULL);
  require(pid > 0);
  callers_left--;
  require(wait_child(pid) == 0);
  return NULL;
}

// The last caller waits for the copies of all others, which is longer than its pauses may be.
static void copies_of_others_do_not_count(void) {
  pthread_t flusher, callers[CALLERS];
  require(!pthread_barrier_init(&all_ready, NULL, CALLERS + 1));
  copies_take(SLOW_COPY_MS);
  require(!pthread_create(&flusher, NULL, flush_for_moments, NULL));
  for (int i = 0; i < CALLERS; i++) require(!pthread_create(&callers[i], NULL, call_once, NULL));
  for (int i = 0; i < CALLERS; i++) require(!pthread_join(callers[i], NULL));
  require(!pthread_join(flusher, NULL));
  copies_take(0);
}

int main(void) {
  int status = CHILD_STATUS;
  pthread_mutexattr_t checked;
  require(!pthread_mutexattr_init(&checked));
  require(!pthread_mutexattr_settype(&checked, PTHREAD_MUTEX_ERRORCHECK));
  require(!pthread_mutex_init(&held_by_caller, &checked));
  use_every_lock();
  // Before the handlers, whose record is for one caller at a time.
  copies_of_others_do_not_count();
  require(!pthread_atfork(prepare1, parent1, child1) && !pthread_atfork(prepare2, parent2, child2));
  require(start(return_status, &status) == CHILD_STATUS);
  copies_the_caller();
  run_on_a_thread(copies_the_caller);
  again_in_the_child();
  run_on_a_thread(again_in_the_child);
  pthread_exit_ends_the_child();
  refusals();
  waits_for(&__waffle_stdio_ofl_lock);
  waits_for(&__waffle_syslog_lock);
  streams_of_other_threads_are_free();
  run_on_a_thread(streams_of_other_threads_are_free);
  require(!pthread_atfork(prepare_nested, NULL, NULL));
  require(start(nothing, NULL) == 0 && nested_pid == -1 && nested_errno == EDEADLK);
  puts("fork call ok");
}
