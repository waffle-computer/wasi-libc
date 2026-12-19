// Waffle: GNU thread names through /proc/self/task/<tid>/comm. gettid and
// the task-ID lookup are in waffle-process.o; without it both naming
// functions fail with ENOSYS. A name is read or written only through a
// descriptor that fstatfs places on procfs, so a file, FIFO, terminal or
// symbolic link that a root without procfs puts at the comm path is never
// read or written.
#define _GNU_SOURCE
#include <wasi/waffle_signal_lock.h>
#include <fcntl.h>
#include <linux/magic.h>
#include <stdio.h>
#include <string.h>
#include <sys/statfs.h>
#include <unistd.h>
#include "pthread_impl.h"

enum { NAME_SIZE = 16, OWNER_MAIN_THREAD = 1 };

// waffle-process.o defines both. Keep them weak so libc.a links alone.
__attribute__((__weak__)) extern pid_t gettid(void);
__attribute__((__weak__)) extern int __waffle_thread_id_of_hook(int local);

// Exit unlinks the thread under the list lock. Snapshot only its local
// number, which never repeats in this image. The child trampoline can still
// be storing the same number when the creator first uses the handle.
static int task_id(pthread_t thread) {
  if (!gettid || !__waffle_thread_id_of_hook) return -ENOSYS;
  pthread_t self = __pthread_self();
  if (thread == self) return gettid();

  int local = 0;
  __waffle_lock_enter();
  __tl_lock();
  for (pthread_t p = self->next; p != self; p = p->next) {
    if (p != thread) continue;
    local = __atomic_load_n(&p->tid, __ATOMIC_ACQUIRE);
    break;
  }
  __tl_unlock();
  __waffle_lock_leave();
  if (!local) return -ESRCH;
  if (local == WASI_INITIAL_THREAD_TID) local = OWNER_MAIN_THREAD;
  return __waffle_thread_id_of_hook(local);
}

// O_NONBLOCK keeps a FIFO from waiting for a partner and O_NOCTTY keeps a
// terminal from becoming the controlling terminal. Procfs never makes comm a
// symbolic link, so O_NOFOLLOW refuses one with ELOOP before it can open a
// device or reach a procfs mounted elsewhere. Anything else that is not on
// procfs fails as a missing procfs would, before any read or write.
static int open_comm(int tid, int access) {
  char path[sizeof "/proc/self/task//comm" + 3 * sizeof(int)];
  snprintf(path, sizeof path, "/proc/self/task/%d/comm", tid);
  int fd = open(path, access | O_NONBLOCK | O_NOCTTY | O_NOFOLLOW | O_CLOEXEC);
  if (fd < 0) return -errno;
  struct statfs fs;
  if (fstatfs(fd, &fs) == 0 && fs.f_type == PROC_SUPER_MAGIC) return fd;
  close(fd);
  return -ENOENT;
}

static int write_name(int fd, const char *input, size_t length) {
  // An empty write clears comm. A second write would replace the first.
  ssize_t n = write(fd, input, length);
  if (n < 0) return errno;
  if ((size_t)n != length) return EIO;
  return 0;
}

// Leaves the name NUL-terminated in record.
static int read_name(int fd, char record[NAME_SIZE]) {
  ssize_t n = read(fd, record, NAME_SIZE);
  if (n < 0) return errno;
  if (!n || record[n - 1] != '\n') return EIO;
  record[n - 1] = 0;
  return 0;
}

// The caller's buffer changes only after the descriptor closes cleanly.
static int transfer_name(int tid, const char *input, size_t length, char *output) {
  int fd = open_comm(tid, input ? O_WRONLY : O_RDONLY);
  if (fd < 0) return -fd;
  char record[NAME_SIZE];
  int status = input ? write_name(fd, input, length) : read_name(fd, record);
  if (close(fd) < 0 && !status) status = errno;
  if (!status && output) memcpy(output, record, strlen(record) + 1);
  return status;
}

static int task_name(pthread_t thread, const char *input, size_t length, char *output) {
  int saved = errno;
  int state;
  pthread_setcancelstate(PTHREAD_CANCEL_DISABLE, &state);
  int tid = task_id(thread);
  int status = tid < 0 ? -tid : transfer_name(tid, input, length, output);
  pthread_setcancelstate(state, NULL);
  errno = saved;
  return status;
}

int pthread_setname_np(pthread_t thread, const char *name) {
  size_t length = strnlen(name, NAME_SIZE);
  if (length == NAME_SIZE) return ERANGE;
  return task_name(thread, name, length, NULL);
}

int pthread_getname_np(pthread_t thread, char *name, size_t capacity) {
  if (capacity < NAME_SIZE) return ERANGE;
  return task_name(thread, NULL, 0, name);
}
