// Compare the qualified pthread profile with Linux. Keep each peer alive until
// its caller has finished using the handle, including the detached case.
// On Waffle, the argument "no-procfs" checks refusals instead: run in a root
// without procfs, the guest plants a file, a FIFO and symbolic links at its
// comm path.
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <sched.h>
#include <time.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dirent.h>
#include <sys/stat.h>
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

#ifdef __wasi__
static const char planted[] = "planted\n";
enum { TASK_MODE = 0755, COMM_MODE = 0644 };

static void check_refused(int set_error, int get_error) {
  char name[NAME_SIZE] = "unchanged";
  errno = EDOM;
  check(pthread_setname_np(pthread_self(), "spoof") == set_error, "refused set");
  check(pthread_getname_np(pthread_self(), name, sizeof name) == get_error, "refused get");
  check(errno == EDOM && !strcmp(name, "unchanged"), "refusal side effects");
}

static void make_directory(const char *path) {
  check(!mkdir(path, TASK_MODE) || errno == EEXIST, path);
}

static void plant_file(const char *path) {
  int fd = open(path, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, COMM_MODE);
  check(fd >= 0, "create planted comm");
  check(write(fd, planted, sizeof planted - 1) == sizeof planted - 1, "write planted comm");
  check(!close(fd), "close planted comm");
}

static void expect_planted(const char *path) {
  char line[sizeof planted];
  int fd = open(path, O_RDONLY | O_CLOEXEC);
  check(fd >= 0, "reopen planted comm");
  check(read(fd, line, sizeof line) == sizeof planted - 1 &&
        !memcmp(line, planted, sizeof planted - 1), "planted comm changed");
  check(!close(fd), "close planted comm");
}

// A writer-less FIFO refuses the nonblocking write open with ENXIO. With a
// reader waiting, the write open succeeds and fstatfs refuses it, so the
// reader sees nothing.
static void check_fifo(const char *path) {
  check(!mkfifo(path, COMM_MODE), "plant FIFO");
  check_refused(ENXIO, ENOENT);
  int reader = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
  check(reader >= 0, "open FIFO reader");
  check_refused(ENOENT, ENOENT);
  char byte;
  check(read(reader, &byte, 1) <= 0, "name reached the FIFO");
  check(!close(reader), "close FIFO reader");
}

// Count the terminals /dev/pts lists, or -1 without one.
static int count_terminals(void) {
  DIR *dir = opendir("/dev/pts");
  if (!dir) return -1;
  int count = 0;
  for (struct dirent *entry; (entry = readdir(dir));) count += entry->d_name[0] != '.';
  closedir(dir);
  return count;
}

// A symbolic link at comm is never followed: real procfs has none there. One
// to a file leaves the file alone, and one to /dev/ptmx allocates no terminal.
static void check_symlinks(const char *comm, const char *task) {
  char target[96];
  snprintf(target, sizeof target, "%s/target", task);
  plant_file(target);
  check(!symlink(target, comm), "plant link to a file");
  check_refused(ELOOP, ELOOP);
  expect_planted(target);
  check(!unlink(comm) && !unlink(target), "remove link to a file");
  int terminals = count_terminals();
  check(!symlink("/dev/ptmx", comm), "plant link to /dev/ptmx");
  check_refused(ELOOP, ELOOP);
  check(count_terminals() == terminals, "link to /dev/ptmx allocated a terminal");
  check(!unlink(comm), "remove link to /dev/ptmx");
}

static void check_spoofed(void) {
  check_refused(ENOENT, ENOENT);
  char task[64], comm[80];
  snprintf(task, sizeof task, "/proc/self/task/%d", (int)gettid());
  snprintf(comm, sizeof comm, "%s/comm", task);
  make_directory("/proc");
  make_directory("/proc/self");
  make_directory("/proc/self/task");
  make_directory(task);
  plant_file(comm);
  check_refused(ENOENT, ENOENT);
  expect_planted(comm);
  check(!unlink(comm), "remove planted comm");
  check_fifo(comm);
  check(!unlink(comm), "remove FIFO");
  check_symlinks(comm, task);
  puts("missing procfs, planted file, FIFO and symbolic links refused");
}

#endif

int main(int argc, char **argv) {
#ifdef __wasi__
  if (argc > 1) {
    check(!strcmp(argv[1], "no-procfs"), "unknown mode");
    check_spoofed();
    return 0;
  }
#else
  (void)argc;
  (void)argv;
#endif
  check_limits(pthread_self());
  puts("self length, empty and newline checks passed");
#ifndef SELF_ONLY
  check_peers();
#endif
  return 0;
}
