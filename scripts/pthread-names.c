// Compare the qualified pthread profile with Linux. Keep each peer alive until
// its caller has finished using the handle, including the detached case.
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <sched.h>
#include <time.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

enum { NAME_SIZE = 16 };
static const char full[] = "123456789abcdef";

static void check(int ok, const char *what) {
  if (ok) return;
  fprintf(stderr, "FAIL pthread names: %s\n", what);
  _exit(1);
}

static void expect_name(pthread_t thread, const char *expected) {
  char name[NAME_SIZE + 1];
  memset(name, '?', sizeof name);
  errno = EDOM;
  check(pthread_getname_np(thread, name, NAME_SIZE) == 0, "get");
#ifdef __wasi__
  check(errno == EDOM, "get changed errno");
#endif
  check(name[NAME_SIZE] == '?' && !memcmp(name, expected, strlen(expected) + 1),
        "wrong name or terminator");
}

static void rename_thread(pthread_t thread, const char *name) {
  errno = EDOM;
  check(pthread_setname_np(thread, name) == 0, "set");
#ifdef __wasi__
  check(errno == EDOM, "set changed errno");
#endif
  expect_name(thread, name);
}

static void check_limits(pthread_t thread) {
  char name[NAME_SIZE] = "unchanged";
  rename_thread(thread, full);
  check(pthread_setname_np(thread, "123456789abcdefg") == ERANGE, "long name");
  check(pthread_getname_np(thread, name, NAME_SIZE - 1) == ERANGE, "short buffer");
  check(!memcmp(name, "unchanged", sizeof "unchanged"), "short buffer overwritten");
  expect_name(thread, full);
  rename_thread(thread, "123456789abcdé");
  check(pthread_setname_np(thread, "123456789abcdeé") == ERANGE, "byte limit");
  expect_name(thread, "123456789abcdé");
  rename_thread(thread, "");
  int old, current;
  check(!pthread_setcancelstate(PTHREAD_CANCEL_DISABLE, &old), "disable cancellation");
  rename_thread(thread, "a\\b\nc\n");
  check(!pthread_setcancelstate(old, &current), "restore cancellation");
  check(current == PTHREAD_CANCEL_DISABLE, "naming enabled cancellation");
  check(old == PTHREAD_CANCEL_ENABLE, "naming disabled cancellation");
}

#ifndef SELF_ONLY
static pthread_t leader;
static pthread_barrier_t gate;
static pid_t peer_id;

static void sync_pair(void) {
  int rc = pthread_barrier_wait(&gate);
  check(rc == 0 || rc == PTHREAD_BARRIER_SERIAL_THREAD, "barrier");
}

static void *nested(void *unused) {
  expect_name(pthread_self(), "creator");
  rename_thread(pthread_self(), "nested");
  expect_name(leader, "parent");
  return unused;
}

static void *peer(void *unused) {
  peer_id = gettid();
  sync_pair();
  expect_name(pthread_self(), "immediate");
  rename_thread(leader, "parent");
  sync_pair();
  sync_pair();
  expect_name(pthread_self(), "direct");
  rename_thread(pthread_self(), "creator");
  pthread_t child;
  check(!pthread_create(&child, NULL, nested, NULL), "nested create");
  check(!pthread_join(child, NULL), "nested join");
  expect_name(pthread_self(), "creator");
  return unused;
}

static void *detached(void *unused) {
  sync_pair();
  expect_name(pthread_self(), "detached");
  sync_pair();
  return unused;
}

static void direct(pid_t tid) {
  char path[80], line[NAME_SIZE];
  snprintf(path, sizeof path, "/proc/self/task/%d/comm", (int)tid);
  int fd = open(path, O_RDWR | O_CLOEXEC);
  check(fd >= 0, "open comm");
  const char expected[] = "a\\b\nc\n\n";
  check(read(fd, line, sizeof line) == sizeof expected - 1 &&
        !memcmp(line, expected, sizeof expected - 1), "raw comm");
  check(write(fd, "direct", 6) == 6, "write comm");
  check(!close(fd), "close comm");
}

// Observe retirement before joining. The handle is still valid, but no
// name operation may follow a retired task or change the caller's buffer.
static void check_exited(pthread_t thread, pid_t tid) {
  char path[64];
  snprintf(path, sizeof path, "/proc/self/task/%d", (int)tid);
  const time_t deadline = time(NULL) + 30;
  while (access(path, F_OK) == 0) {
    check(time(NULL) < deadline, "peer did not retire");
    sched_yield();
  }
  check(errno == ENOENT, "task directory after exit");
  char name[NAME_SIZE] = "unchanged";
  errno = EDOM;
  int get = pthread_getname_np(thread, name, sizeof name);
  int set = pthread_setname_np(thread, "gone");
#ifdef __wasi__
  check(get == ESRCH && set == ESRCH, "exited peer");
  check(errno == EDOM && !strcmp(name, "unchanged"), "failed lookup side effects");
#else
  // Linux libc may try the procfs path after the kernel has removed it.
  check((get == ENOENT || get == ESRCH) && (set == ENOENT || set == ESRCH), "exited peer");
#endif
}

static void check_peers(void) {
  leader = pthread_self();
  rename_thread(leader, "leader");
  check(!pthread_barrier_init(&gate, NULL, 2), "init");
  pthread_t other;
  check(!pthread_create(&other, NULL, peer, NULL), "create");
  rename_thread(other, "immediate");
  sync_pair();
  sync_pair();
  expect_name(leader, "parent");
  check_limits(other);
  direct(peer_id);
  expect_name(other, "direct");
  sync_pair();
  check_exited(other, peer_id);
  check(!pthread_join(other, NULL), "join");
  expect_name(leader, "parent");
  check(!pthread_create(&other, NULL, detached, NULL), "detached create");
  check(!pthread_detach(other), "detach");
  rename_thread(other, "detached");
  sync_pair();
  sync_pair();
  check(!pthread_barrier_destroy(&gate), "destroy");
  puts("immediate peer, main, procfs, nested and detached names agree");
}
#endif

int main(void) {
  check_limits(pthread_self());
  puts("self length, empty and newline checks passed");
#ifndef SELF_ONLY
  check_peers();
#endif
  return 0;
}
