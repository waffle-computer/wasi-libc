// Named semaphores over a scripted kernel. With WITH_PROFILE this file
// defines the five semaphore hooks that waffle-fs-hooks.c otherwise defines
// over runtime_fs, so the files are real (a preopened /dev/shm) and the
// counting is this file's. Without it, the plain link has no hooks.
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <semaphore.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define CHECK(condition)                                                       \
  do {                                                                         \
    if (!(condition)) {                                                        \
      fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #condition);          \
      exit(1);                                                                 \
    }                                                                          \
  } while (0)

#define FAILS_WITH(call, error) CHECK((call) == -1 && errno == (error))
#define OPEN_FAILS_WITH(call, error)                                           \
  CHECK((call) == SEM_FAILED && errno == (error))

static void check_limits(void) {
  CHECK(sysconf(_SC_SEM_NSEMS_MAX) == 4096 && SEM_NSEMS_MAX == 4096);
  CHECK(sysconf(_SC_SEM_VALUE_MAX) == SEM_VALUE_MAX);
}

#ifndef WITH_PROFILE
int main(void) {
  check_limits();
  OPEN_FAILS_WITH(sem_open("plain", O_CREAT, 0600, 1), ENOSYS);
  FAILS_WITH(sem_unlink("plain"), ENOENT);
  sem_t unnamed;
  CHECK(sem_init(&unnamed, 0, 1) == 0);
  FAILS_WITH(sem_close(&unnamed), EINVAL);
  puts("sem_open plain ok");
  return 0;
}
#else
#define __WAFFLE_PROFILE_HOOKS_DEFINED
#include <wasi/waffle_posix.h>

enum {
  WAIT_TRY = __WAFFLE_SEM_WAIT_TRY,
  WAIT_BLOCK = __WAFFLE_SEM_WAIT_BLOCK,
  WAIT_UNTIL = __WAFFLE_SEM_WAIT_UNTIL,
};
// The mark sem_open writes into __val[2] (waffle_sem_named.h).
#define NAMED_MARK 0x4d455357
#define MAX_IDS 32
#define NS_PER_S 1000000000LL
#define LONGEST_NAME 251
// More than sem_open and the calls under it use.
#define DIRTY_STACK_BYTES 16384
// No run opens a descriptor at or above this number.
#define FD_LIMIT 64

// The scripted kernel: one count per file, and ids that name a file. An open
// id holds the file, so its inode number is not reused before the detach.
static struct {
  ino_t ino;
  int open;
  int held_fd;
} ids[MAX_IDS];
static uint32_t next_id = 1;
static struct {
  ino_t ino;
  uint32_t value;
} counts[MAX_IDS];
static int open_ids;
static __wasi_errno_t attach_error;
static __wasi_errno_t wait_answer;
static uint32_t last_mode;
static int64_t last_deadline;
static int marked_frees;

static uint32_t *count_of(ino_t ino) {
  for (int i = 0; i < MAX_IDS; i++) {
    if (counts[i].ino == ino)
      return &counts[i].value;
  }
  for (int i = 0; i < MAX_IDS; i++) {
    if (!counts[i].ino) {
      counts[i].ino = ino;
      return &counts[i].value;
    }
  }
  abort();
}

static uint32_t *count_by_id(uint32_t id) {
  if (id == 0 || id >= next_id || !ids[id].open)
    return 0;
  return count_of(ids[id].ino);
}

// Another descriptor of the file. WASI has no dup, so this finds its name.
static int hold(ino_t ino) {
  DIR *dir = opendir("/dev/shm");
  CHECK(dir);
  int held = -1;
  struct dirent *entry;
  while (held < 0 && (entry = readdir(dir))) {
    struct stat st;
    if (fstatat(dirfd(dir), entry->d_name, &st, 0) == 0 && st.st_ino == ino)
      held = openat(dirfd(dir), entry->d_name, O_RDONLY);
  }
  closedir(dir);
  CHECK(held >= 0);
  return held;
}

__wasi_errno_t __waffle_sem_attach_hook(__wasi_fd_t fd, uint32_t *id) {
  if (attach_error)
    return attach_error;
  struct stat st;
  uint32_t value;
  CHECK(fstat(fd, &st) == 0);
  if (st.st_size < (off_t)sizeof(sem_t))
    return EINVAL;
  CHECK(pread(fd, &value, sizeof value, 0) == sizeof value);
  CHECK(next_id < MAX_IDS);
  // The file holds the count until a semaphore of it is open.
  uint32_t *count = count_of(st.st_ino);
  int shared = 0;
  for (uint32_t i = 1; i < next_id; i++)
    shared |= ids[i].open && ids[i].ino == st.st_ino;
  if (!shared)
    *count = value;
  ids[next_id].ino = st.st_ino;
  ids[next_id].open = 1;
  ids[next_id].held_fd = hold(st.st_ino);
  open_ids++;
  *id = next_id++;
  return 0;
}

__wasi_errno_t __waffle_sem_detach_hook(uint32_t id) {
  if (!count_by_id(id))
    return EINVAL;
  ids[id].open = 0;
  CHECK(close(ids[id].held_fd) == 0);
  open_ids--;
  return 0;
}

__wasi_errno_t __waffle_sem_wait_hook(uint32_t id, uint32_t mode,
                                      int64_t deadline_ns) {
  uint32_t *count = count_by_id(id);
  if (!count)
    return EINVAL;
  last_mode = mode;
  last_deadline = deadline_ns;
  if (*count) {
    --*count;
    return 0;
  }
  if (mode == WAIT_TRY)
    return EAGAIN;
  return wait_answer;
}

__wasi_errno_t __waffle_sem_post_hook(uint32_t id) {
  uint32_t *count = count_by_id(id);
  if (!count)
    return EINVAL;
  if (*count == SEM_VALUE_MAX)
    return EOVERFLOW;
  ++*count;
  return 0;
}

__wasi_errno_t __waffle_sem_getvalue_hook(uint32_t id, uint32_t *value) {
  uint32_t *count = count_by_id(id);
  if (!count)
    return EINVAL;
  *value = *count;
  return 0;
}

// sem_close frees the node; the mark must be gone by then.
void __real___libc_free(void *);
void __wrap___libc_free(void *p) {
  if (p && ((sem_t *)p)->__val[2] == NAMED_MARK)
    marked_frees++;
  __real___libc_free(p);
}

static int value_of(sem_t *sem) {
  int value = -1;
  CHECK(sem_getvalue(sem, &value) == 0);
  return value;
}

// The entries of /dev/shm, so a failed call can be shown to leave none.
static int entries(void) {
  DIR *dir = opendir("/dev/shm");
  CHECK(dir);
  int found = 0;
  struct dirent *entry;
  while ((entry = readdir(dir)))
    found += entry->d_name[0] != '.';
  closedir(dir);
  return found;
}

static int open_fds(void) {
  int found = 0;
  struct stat st;
  for (int fd = 0; fd < FD_LIMIT; fd++)
    found += fstat(fd, &st) == 0;
  return found;
}

static void check_names(void) {
  char name[LONGEST_NAME + 3];
  name[0] = '/';
  memset(name + 1, 'n', LONGEST_NAME + 1);
  name[LONGEST_NAME + 2] = 0;
  OPEN_FAILS_WITH(sem_open(name, O_CREAT, 0600, 0), ENAMETOOLONG);
  FAILS_WITH(sem_unlink(name), ENOENT);
  name[LONGEST_NAME + 1] = 0;
  sem_t *longest = sem_open(name, O_CREAT, 0600, 0);
  CHECK(longest != SEM_FAILED);
  CHECK(sem_close(longest) == 0 && sem_unlink(name) == 0);

  const char *invalid[] = {"", "/", "//", "a/b", "/a/"};
  for (size_t i = 0; i < sizeof invalid / sizeof *invalid; i++) {
    OPEN_FAILS_WITH(sem_open(invalid[i], O_CREAT, 0600, 0), EINVAL);
    FAILS_WITH(sem_unlink(invalid[i]), ENOENT);
  }
  // As glibc: "." names the file sem.. and is no directory.
  sem_t *dot = sem_open(".", O_CREAT | O_EXCL, 0600, 0);
  CHECK(dot != SEM_FAILED);
  CHECK(access("/dev/shm/sem..", F_OK) == 0);
  CHECK(sem_close(dot) == 0 && sem_unlink(".") == 0);
  CHECK(entries() == 0);
}

// Leaves nonzero bytes where the next call's locals go, so that any it writes
// to a file without setting them show.
__attribute__((__noinline__)) static void dirty_stack(void) {
  volatile unsigned char used[DIRTY_STACK_BYTES];
  for (size_t i = 0; i < sizeof used; ++i)
    used[i] = 0xff;
}

static void check_open_close(void) {
  int fds = open_fds();
  dirty_stack();
  sem_t *sem = sem_open("/alpha", O_CREAT, 0600, 3);
  CHECK(sem != SEM_FAILED);
  CHECK(access("/dev/shm/sem.alpha", F_OK) == 0);
  CHECK(entries() == 1);
  int file = open("/dev/shm/sem.alpha", O_RDONLY);
  sem_t written;
  CHECK(read(file, &written, sizeof written) == sizeof written && close(file) == 0);
  CHECK(written.__val[0] == 3 && !written.__val[1] && !written.__val[2] && !written.__val[3]);
  // The only descriptor left open is the one the scripted kernel holds.
  CHECK(open_fds() == fds + 1);
  CHECK(value_of(sem) == 3);
  CHECK(sem_trywait(sem) == 0 && value_of(sem) == 2);
  CHECK(sem_post(sem) == 0 && value_of(sem) == 3);

  // One address and one id for the file, and one reference for each open.
  CHECK(sem_open("alpha", 0) == sem);
  CHECK(sem_open("///alpha", O_CREAT, 0600, 1u << 31) == sem);
  CHECK(open_ids == 1);
  OPEN_FAILS_WITH(sem_open("alpha", O_CREAT | O_EXCL, 0600, 0), EEXIST);
  CHECK(open_ids == 1 && entries() == 1);
  CHECK(sem_close(sem) == 0 && sem_close(sem) == 0 && open_ids == 1);
  CHECK(sem_post(sem) == 0 && value_of(sem) == 4);
  CHECK(marked_frees == 0);
  CHECK(sem_close(sem) == 0 && open_ids == 0);
  CHECK(marked_frees == 0);
  sem_t unnamed;
  FAILS_WITH(sem_close(&unnamed), EINVAL);

  OPEN_FAILS_WITH(sem_open("missing", 0), ENOENT);
  OPEN_FAILS_WITH(sem_open("big", O_CREAT, 0600, (unsigned)SEM_VALUE_MAX + 1),
                  EINVAL);
  CHECK(entries() == 1);

  // An unlinked semaphore keeps working, and its name makes a new one.
  // This kernel does not write counts back, so the file still holds 3.
  sem = sem_open("alpha", 0);
  CHECK(sem != SEM_FAILED && value_of(sem) == 3);
  CHECK(sem_unlink("alpha") == 0 && entries() == 0);
  CHECK(sem_post(sem) == 0 && value_of(sem) == 4);
  sem_t *again = sem_open("alpha", O_CREAT | O_EXCL, 0600, 0);
  CHECK(again != SEM_FAILED && again != sem && value_of(again) == 0);
  CHECK(sem_close(again) == 0 && sem_close(sem) == 0 && open_ids == 0);
  CHECK(sem_unlink("alpha") == 0);
  FAILS_WITH(sem_unlink("alpha"), ENOENT);
}

static void check_attach_failure(void) {
  attach_error = EMFILE;
  OPEN_FAILS_WITH(sem_open("full", O_CREAT, 0600, 0), EMFILE);
  CHECK(entries() == 0);
  attach_error = 0;
}

static void check_waits(void) {
  sem_t *sem = sem_open("waits", O_CREAT | O_EXCL, 0600, 1);
  CHECK(sem != SEM_FAILED);
  CHECK(sem_wait(sem) == 0 && last_mode == WAIT_BLOCK);
  FAILS_WITH(sem_trywait(sem), EAGAIN);
  CHECK(last_mode == WAIT_TRY);

  wait_answer = EINTR;
  FAILS_WITH(sem_wait(sem), EINTR);
  wait_answer = ETIMEDOUT;
  struct timespec at = {.tv_sec = 12, .tv_nsec = 345};
  FAILS_WITH(sem_timedwait(sem, &at), ETIMEDOUT);
  CHECK(last_mode == WAIT_UNTIL && last_deadline == 12 * NS_PER_S + 345);
  at.tv_sec = -5;
  FAILS_WITH(sem_timedwait(sem, &at), ETIMEDOUT);
  CHECK(last_deadline == 0);
  at.tv_sec = (time_t)(INT64_MAX / NS_PER_S);
  at.tv_nsec = 999999999;
  FAILS_WITH(sem_timedwait(sem, &at), ETIMEDOUT);
  CHECK(last_deadline == INT64_MAX);

  // As musl: a bad time is EINVAL only when the call would wait.
  at.tv_nsec = NS_PER_S;
  FAILS_WITH(sem_timedwait(sem, &at), EINVAL);
  CHECK(last_mode == WAIT_TRY);
  CHECK(sem_post(sem) == 0);
  CHECK(sem_timedwait(sem, &at) == 0 && value_of(sem) == 0);

  // A full count is the kernel's EOVERFLOW.
  CHECK(sem_close(sem) == 0 && sem_unlink("waits") == 0);
  sem = sem_open("waits", O_CREAT, 0600, SEM_VALUE_MAX);
  FAILS_WITH(sem_post(sem), EOVERFLOW);
  CHECK(sem_close(sem) == 0 && sem_unlink("waits") == 0);
}

static void check_unnamed(void) {
  // Unnamed semaphores never reach the kernel.
  sem_t sem;
  int ids_before = (int)next_id;
  CHECK(sem_init(&sem, 0, 1) == 0 && sem_trywait(&sem) == 0);
  FAILS_WITH(sem_trywait(&sem), EAGAIN);
  CHECK(sem_post(&sem) == 0 && value_of(&sem) == 1);
  CHECK((int)next_id == ids_before);
}

int main(void) {
  check_limits();
  check_names();
  check_open_close();
  check_attach_failure();
  check_waits();
  check_unnamed();
  CHECK(open_ids == 0 && marked_frees == 0 && entries() == 0);
  puts("sem_open ok");
  return 0;
}
#endif
