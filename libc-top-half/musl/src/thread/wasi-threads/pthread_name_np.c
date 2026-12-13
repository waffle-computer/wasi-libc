// Waffle's opt-in process profile for a host that keeps /proc/self/task
// routed to the real procfs throughout each call.
#define _GNU_SOURCE
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include "pthread_impl.h"

enum { NAME_SIZE = 16, OWNER_MAIN_THREAD = 1 };

__attribute__((import_module("runtime_proc"), import_name("thread_id_of")))
extern int __waffle_thread_id_of(int selector);

// Exit unlinks the thread under the list lock. Snapshot only its local
// number, which never repeats in this image. The child trampoline can still
// be storing the same number when the creator first uses the handle.
static int task_id(pthread_t thread) {
  pthread_t self = __pthread_self();
  if (thread == self) return gettid();

  int local = 0;
  __tl_lock();
  for (pthread_t p = self->next; p != self; p = p->next) {
    if (p != thread) continue;
    local = __atomic_load_n(&p->tid, __ATOMIC_ACQUIRE);
    break;
  }
  __tl_unlock();
  if (!local) return -ESRCH;
  if (local == WASI_INITIAL_THREAD_TID) local = OWNER_MAIN_THREAD;
  return __waffle_thread_id_of(local);
}

static int transfer_name(int tid, const char *input, size_t length, char *output) {
  char path[sizeof "/proc/self/task//comm" + 3 * sizeof(int)];
  snprintf(path, sizeof path, "/proc/self/task/%d/comm", tid);
  int fd = open(path, (input ? O_WRONLY : O_RDONLY) | O_CLOEXEC);
  if (fd < 0) return errno;

  char record[NAME_SIZE];
  int status = 0;
  ssize_t n;
  if (input) {
    // An empty write clears comm. A second write would replace the first.
    n = write(fd, input, length);
    if (n < 0) status = errno;
    else if ((size_t)n != length) status = EIO;
  } else {
    n = read(fd, record, sizeof record);
    if (n < 0) status = errno;
    else if (!n || record[n - 1] != '\n') status = EIO;
  }
  if (close(fd) < 0 && !status) status = errno;
  if (!status && output) {
    record[n - 1] = 0;
    memcpy(output, record, n);
  }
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
