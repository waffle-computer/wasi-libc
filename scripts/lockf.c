// lockf beside the fcntl locks of another process. Each line is what a call answers, and Linux
// prints the same: cc scripts/lockf.c.
//
// - On Linux and in Waffle the other process is this program again. It does what comes through a
//   pipe.
// - With -DFAKE_KERNEL a small table of locked bytes stands behind waffle-locks.o, for both
//   processes. What only a kernel can do, such as waiting, stays out there and with an argument.
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <spawn.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define FILE_NAME "lockf.data"
enum { READ_LOCK = F_RDLCK, WRITE_LOCK = F_WRLCK, NO_LOCK = F_UNLCK };
enum job { SET, GET, LOCK_AT, LOCK_AFTER_PAUSE, UNLOCK_AFTER_PAUSE };
enum { PAUSE_MS = 200 };

struct order {
  enum job job;
  int type;
  long long start, length;
};
struct answer {
  int error, type;
  long long start, length;
  pid_t pid;
};

static void must(int is_true, const char *what) {
  if (is_true) return;
  perror(what);
  exit(1);
}

static struct answer record_lock(int fd, int cmd, struct order order) {
  struct flock lock = {.l_type = order.type, .l_whence = SEEK_SET,
                       .l_start = order.start, .l_len = order.length};
  struct answer answer = {.error = fcntl(fd, cmd, &lock) ? errno : 0};
  answer.type = lock.l_type;
  answer.start = lock.l_start;
  answer.length = lock.l_len;
  answer.pid = lock.l_pid;
  return answer;
}

#ifdef FAKE_KERNEL
enum { BYTES = 64, MINE = 0, OTHERS = 1 };
static char held[2][BYTES + 1];  // The last byte is everything behind the others.
static int now = MINE;

static int blocks(int process, int byte, uint32_t type) {
  int has = held[process][byte] - 1;
  return has == WRITE_LOCK || (has == READ_LOCK && type == WRITE_LOCK);
}

int32_t __wrap___waffle_rf_fd_lock(uint32_t fd, uint32_t cmd, uint32_t type, uint32_t whence,
                                   int64_t start, int64_t length, void *out) {
  int flags = fcntl(fd, F_GETFL);
  if (flags < 0) return EBADF;
  if (whence == SEEK_CUR) start += lseek(fd, 0, SEEK_CUR);
  int64_t end = length ? start + length : BYTES + 1;
  if (length < 0) {
    end = start;
    start += length;
  }
  if (start < 0) return EINVAL;
  if (cmd && type == WRITE_LOCK && (flags & O_ACCMODE) == O_RDONLY) return EBADF;
  int byte = start;
  while (byte < end && !blocks(!now, byte, type)) byte++;
  if (cmd) {
    if (byte < end && type != NO_LOCK) return EAGAIN;
    memset(held[now] + start, type == NO_LOCK ? 0 : type + 1, end - start);
    return 0;
  }
  struct { uint32_t type; int32_t pid; int64_t start, length; } found = {.type = NO_LOCK};
  if (byte < end) {
    int from = byte, to = byte;
    while (from > 0 && held[!now][from - 1] == held[!now][byte]) from--;
    while (to <= BYTES && held[!now][to] == held[!now][byte]) to++;
    found.type = held[!now][byte] - 1;
    found.pid = now == MINE ? 0 : getpid();
    found.start = from;
    found.length = to > BYTES ? 0 : to - from;
  }
  memcpy(out, &found, sizeof found);
  return 0;
}

pid_t getpid(void) { return 42; }

static struct answer other(struct order order) {
  int fd = open(FILE_NAME, O_RDWR);
  now = OTHERS;
  struct answer answer = record_lock(fd, order.job == GET ? F_GETLK : F_SETLK, order);
  now = MINE;
  close(fd);
  return answer;
}
static void start_other(char *self) { (void)self; }
static void kernel_part(int fd) { (void)fd; }
#else
static void pause_for(int ms) {
  struct timespec time = {0, ms * 1000000L};
  nanosleep(&time, NULL);
}

static int orders, answers;
static pid_t other_pid;

static int be_other(void) {
  int fd = open(FILE_NAME, O_RDWR);
  must(fd >= 0, "open in the other process");
  struct order order;
  while (read(STDIN_FILENO, &order, sizeof order) == sizeof order) {
    struct answer answer = {0};
    if (order.job == SET) answer = record_lock(fd, F_SETLK, order);
    if (order.job == GET) answer = record_lock(fd, F_GETLK, order);
    if (order.job >= LOCK_AT) {
      must(lseek(fd, order.start, SEEK_SET) == order.start, "lseek");
      // The answer goes first: the caller goes on while this one waits.
      if (order.job != LOCK_AT) must(write(STDOUT_FILENO, &answer, sizeof answer) > 0, "write");
      if (order.job != LOCK_AT) pause_for(PAUSE_MS);
      int op = order.job == UNLOCK_AFTER_PAUSE ? F_ULOCK : F_LOCK;
      answer.error = lockf(fd, op, order.length) ? errno : 0;
      if (order.job == UNLOCK_AFTER_PAUSE) continue;
    }
    must(write(STDOUT_FILENO, &answer, sizeof answer) == sizeof answer, "write");
  }
  return 0;
}

static void start_other(char *self) {
  extern char **environ;
  int to[2], from[2];
  must(!pipe2(to, O_CLOEXEC) && !pipe2(from, O_CLOEXEC), "pipe2");
  posix_spawn_file_actions_t actions;
  posix_spawn_file_actions_init(&actions);
  posix_spawn_file_actions_adddup2(&actions, to[0], STDIN_FILENO);
  posix_spawn_file_actions_adddup2(&actions, from[1], STDOUT_FILENO);
  char *args[] = {self, "other", NULL};
  errno = posix_spawn(&other_pid, self, &actions, NULL, args, environ);
  must(!errno, "posix_spawn");
  posix_spawn_file_actions_destroy(&actions);
  close(to[0]);
  close(from[1]);
  orders = to[1];
  answers = from[0];
}

static struct answer next_answer(void) {
  struct answer answer;
  must(read(answers, &answer, sizeof answer) == sizeof answer, "read");
  return answer;
}

static struct answer other(struct order order) {
  must(write(orders, &order, sizeof order) == sizeof order, "write");
  return next_answer();
}
#endif

static const char *result(int error) {
  if (!error) return "ok";
  if (error == EACCES) return "EACCES";
  if (error == EAGAIN) return "EAGAIN";
  if (error == EBADF) return "EBADF";
  if (error == EDEADLK) return "EDEADLK";
  if (error == EINVAL) return "EINVAL";
  return strerror(error);
}

static void try_at(int fd, const char *what, int op, off_t position, off_t length) {
  if (position >= 0) must(lseek(fd, position, SEEK_SET) == position, "lseek");
  errno = 0;
  int code = lockf(fd, op, length);
  printf("%s: %d %s\n", what, code, result(errno));
}

static void others(const char *what, int type, long long start, long long length) {
  struct answer answer = other((struct order){SET, type, start, length});
  printf("the other's %s: %s\n", what, result(answer.error));
}

// What the other process finds in the way of a lock on everything.
static void show_mine(const char *what, long long start) {
  struct answer answer = other((struct order){GET, WRITE_LOCK, start, 0});
  if (answer.type == NO_LOCK) {
    printf("%s: nothing is locked\n", what);
    return;
  }
  printf("%s: %s lock from %lld, length %lld, %s\n", what,
         answer.type == WRITE_LOCK ? "write" : "read", answer.start, answer.length,
         answer.pid == getpid() ? "mine" : "of somebody else");
}

static void library_part(int fd) {
  others("write lock on 10 to 19", WRITE_LOCK, 10, 10);
  try_at(fd, "test before it", F_TEST, 0, 10);
  try_at(fd, "test its first byte", F_TEST, 0, 11);
  try_at(fd, "test its last byte", F_TEST, 19, 1);
  try_at(fd, "test behind it", F_TEST, 20, 0);
  try_at(fd, "test to the end", F_TEST, 5, 0);
  try_at(fd, "test backwards", F_TEST, 21, -2);
  try_at(fd, "test backwards from its end", F_TEST, 20, -1);
  try_at(fd, "try its bytes", F_TLOCK, 12, 2);
  try_at(fd, "unlock its bytes", F_ULOCK, 12, 2);
  try_at(fd, "test them again", F_TEST, 12, 2);
  others("read lock on 10 to 19", READ_LOCK, 10, 10);
  try_at(fd, "test a read lock", F_TEST, 12, 2);
  try_at(fd, "try a read lock's bytes", F_TLOCK, 12, 2);
  others("unlock", NO_LOCK, 0, 0);

  try_at(fd, "lock 30 to 39", F_LOCK, 30, 10);
  show_mine("then", 0);
  others("write lock on 39", WRITE_LOCK, 39, 1);
  others("read lock on 39", READ_LOCK, 39, 1);
  others("write lock on 40", WRITE_LOCK, 40, 1);
  try_at(fd, "test my own", F_TEST, 30, 10);
  try_at(fd, "lock my own again", F_TLOCK, 30, 10);
  try_at(fd, "unlock 33 to 35", F_ULOCK, 36, -3);
  show_mine("the first half", 0);
  show_mine("the second half", 33);
  others("unlock", NO_LOCK, 0, 0);
  try_at(fd, "lock 25 to 29 backwards", F_TLOCK, 30, -5);
  show_mine("joined", 0);
  try_at(fd, "unlock all", F_ULOCK, 0, 0);
  show_mine("then", 0);
  try_at(fd, "lock from 50 on", F_TLOCK, 50, 0);
  show_mine("then", 0);
  try_at(fd, "unlock all", F_ULOCK, 0, 0);

  try_at(fd, "backwards past the start", F_TLOCK, 3, -4);
  try_at(fd, "an unknown operation", 4, 0, 1);
  try_at(-1, "an unknown operation without a file", -1, -1, 1);
  try_at(-1, "test without a file", F_TEST, -1, 1);
  try_at(-1, "lock without a file", F_LOCK, -1, 1);
  int reader = open(FILE_NAME, O_RDONLY);
  must(reader >= 0, "open to read");
  try_at(reader, "test a file open for reading", F_TEST, 0, 1);
  try_at(reader, "try a file open for reading", F_TLOCK, 0, 1);
  try_at(reader, "lock a file open for reading", F_LOCK, 0, 1);
  try_at(reader, "unlock a file open for reading", F_ULOCK, 0, 1);
  close(reader);
  must(!lockf64(fd, F_TEST, 0), "lockf64");
}

#ifndef FAKE_KERNEL
static long long milliseconds(void) {
  struct timespec time;
  clock_gettime(CLOCK_MONOTONIC, &time);
  return time.tv_sec * 1000LL + time.tv_nsec / 1000000;
}

static void kernel_part(int fd) {
  try_at(fd, "lock 0 to 4", F_LOCK, 0, 5);
  other((struct order){LOCK_AFTER_PAUSE, 0, 0, 5});
  struct pollfd more = {.fd = answers, .events = POLLIN};
  printf("the other waits: %s\n", poll(&more, 1, 2 * PAUSE_MS) ? "no" : "yes");
  try_at(fd, "unlock 0 to 4", F_ULOCK, 0, 5);
  printf("the other wakes up: %s\n", result(next_answer().error));
  try_at(fd, "its bytes", F_TEST, 0, 5);

  other((struct order){UNLOCK_AFTER_PAUSE, 0, 0, 5});
  long long begin = milliseconds();
  try_at(fd, "wait for 0 to 4", F_LOCK, 0, 5);
  printf("waited: %s\n", milliseconds() - begin >= PAUSE_MS / 2 ? "yes" : "no");

  others("write lock on 10", WRITE_LOCK, 10, 1);
  other((struct order){LOCK_AFTER_PAUSE, 0, 0, 5});
  pause_for(2 * PAUSE_MS);
  try_at(fd, "wait for each other", F_LOCK, 10, 1);
  try_at(fd, "unlock 0 to 4", F_ULOCK, 0, 5);
  printf("the other wakes up: %s\n", result(next_answer().error));
  others("unlock", NO_LOCK, 0, 0);

  try_at(fd, "lock everything", F_TLOCK, 0, 0);
  int second = dup(fd);
  close(second);
  show_mine("a duplicate closed", 0);
  try_at(fd, "lock everything", F_TLOCK, 0, 0);
  close(open(FILE_NAME, O_RDONLY));
  show_mine("another descriptor closed", 0);

  others("write lock on 10 to 19", WRITE_LOCK, 10, 10);
  try_at(fd, "test it", F_TEST, 0, 0);
  close(orders);
  int status;
  must(waitpid(other_pid, &status, 0) == other_pid, "waitpid");
  printf("the other ends: %d\n", status);
  try_at(fd, "lock what it had", F_TLOCK, 0, 0);
}
#endif

int main(int argc, char **argv) {
#ifndef FAKE_KERNEL
  if (argc > 1 && !strcmp(argv[1], "other")) return be_other();
#endif
  setvbuf(stdout, NULL, _IOLBF, 0);
  int fd = open(FILE_NAME, O_RDWR | O_CREAT | O_TRUNC, 0644);
  must(fd >= 0, "open");
  start_other(argv[0]);
  library_part(fd);
  if (argc < 2) kernel_part(fd);
  close(fd);
  unlink(FILE_NAME);
}
