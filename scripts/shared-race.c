// Stall a change to one request. Its aliases share that claim, but unrelated
// operations must still reach the allocator and the mapping list.
#define _GNU_SOURCE
#define _WAFFLE_CONTINUATION_FORK
#define _WASI_EMULATED_MMAN
#define __WAFFLE_PROFILE_HOOKS_DEFINED
#include <assert.h>
#include <errno.h>
#include <pthread.h>
#include <semaphore.h>
#include <sys/mman.h>
#include <unistd.h>
#include <wasi/waffle_posix.h>

enum { FILE_FD = 42, PAGE = 65536 };
static sem_t dropping, resume;
static int attempts, references;
static __waffle_mapping_t shared;

__wasi_errno_t __waffle_mmap_shared_hook(uint32_t op, int fd, int64_t offset,
                                         uint32_t length, uint32_t prot,
                                         void *old, uint32_t old_length,
                                         void *copy, void *twin,
                                         uint32_t capacity,
                                         __waffle_mapping_t *out) {
  if (op == __WAFFLE_MAP) {
    assert(fd == FILE_FD && !old && !old_length && prot == PROT_WRITE);
    assert(length == PAGE && (offset == 0 || offset == PAGE));
    shared.bytes = 2 * PAGE;
    if (capacity) {
      assert(copy && twin && capacity == shared.bytes);
      assert(!references || (shared.base == copy && shared.shadow == twin));
      shared.base = copy;
      shared.shadow = twin;
      references++;
    }
    *out = shared;
    out->bias = offset;
    return 0;
  }
  assert(op == __WAFFLE_UNMAP && fd == -1 && !length && !prot && !offset);
  assert(!copy && !twin && !capacity && old_length == PAGE);
  assert(old == (char *)shared.base + (references - 1) * PAGE);
  if (!attempts++) {
    assert(!sem_post(&dropping));
    assert(!sem_wait(&resume));
    return EBUSY;
  }
  *out = (__waffle_mapping_t){.released = !--references};
  return 0;
}

// As in threaded-fork-tz.c, a successful reservation resumes the parent.
enum { CHILD_PID = 17 };
static int reservations;
int32_t __waffle_rp_signal(int32_t sig, int32_t mode) { return 0; }
int32_t __waffle_rp_fork_reserve(void) {
  reservations++;
  return 0;
}
int32_t __wafflify_suspend(int32_t arena, int32_t len) { return 1; }
int32_t __waffle_rp_fork_resume(void) { return CHILD_PID; }

static void *drop_view(void *ptr) {
  assert(munmap(ptr, 1) == -1 && errno == EBUSY);
  return NULL;
}

int main(void) {
  pthread_t worker;
  assert(!sem_init(&dropping, 0, 0) && !sem_init(&resume, 0, 0));
  char *first = mmap(NULL, 1, PROT_WRITE, MAP_SHARED, FILE_FD, 0);
  assert(first != MAP_FAILED);
  char *next = mmap(NULL, 1, PROT_WRITE, MAP_SHARED, FILE_FD, PAGE);
  assert(next == first + PAGE && references == 2);
  assert(!pthread_create(&worker, NULL, drop_view, next));
  assert(!sem_wait(&dropping));
  assert(fork() == -1 && errno == EAGAIN && !reservations);
  assert(munmap(next, 1) == -1 && errno == EINVAL);
  assert(munmap(first, 1) == -1 && errno == EINVAL);
  assert(mprotect(first, 1, PROT_READ) == -1 && errno == EBUSY);
  char *other = mmap(NULL, 1, PROT_WRITE, MAP_ANON | MAP_PRIVATE, -1, 0);
  assert(other != MAP_FAILED && other != next && !munmap(other, 1));
  assert(!sem_post(&resume));
  assert(!pthread_join(worker, NULL));
  assert(fork() == CHILD_PID && reservations == 1);
  assert(!munmap(next, 1) && references == 1);
  assert(!munmap(first, 1) && !references && attempts == 3);
  assert(!sem_destroy(&resume) && !sem_destroy(&dropping));
  return 0;
}
