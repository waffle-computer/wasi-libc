// Pause a detach while another thread tries to unmap the same range.
#define _WASI_EMULATED_MMAN
#define __WAFFLE_PROFILE_HOOKS_DEFINED
#include <assert.h>
#include <errno.h>
#include <pthread.h>
#include <semaphore.h>
#include <sys/mman.h>
#include <wasi/waffle_posix.h>

enum { FILE_FD = 42, MAPPING_ID = 7 };
static sem_t detaching, resume;
static int attempts;

__wasi_errno_t __waffle_mmap_shared_attach_hook(uint32_t fd, void *addr,
                                                uint32_t length,
                                                uint64_t offset, uint32_t *id) {
  assert(fd == FILE_FD && addr && length && !offset);
  *id = MAPPING_ID;
  return 0;
}

__wasi_errno_t __waffle_mmap_shared_detach_hook(uint32_t id) {
  assert(id == MAPPING_ID);
  if (++attempts > 1)
    return 0;
  assert(!sem_post(&detaching));
  assert(!sem_wait(&resume));
  return EBUSY;
}

static void *drop_view(void *ptr) {
  assert(munmap(ptr, 1) == -1 && errno == EBUSY);
  return NULL;
}

int main(void) {
  pthread_t worker;
  assert(!sem_init(&detaching, 0, 0) && !sem_init(&resume, 0, 0));
  char *ptr = mmap(NULL, 1, PROT_WRITE, MAP_SHARED, FILE_FD, 0);
  assert(ptr != MAP_FAILED);
  assert(!pthread_create(&worker, NULL, drop_view, ptr));
  assert(!sem_wait(&detaching));
  // The worker owns the extent, but unrelated mappings must still work.
  assert(munmap(ptr, 1) == -1 && errno == EINVAL);
  char *other = mmap(NULL, 1, PROT_WRITE, MAP_ANON | MAP_PRIVATE, -1, 0);
  assert(other != MAP_FAILED && other != ptr && !munmap(other, 1));
  assert(!sem_post(&resume));
  assert(!pthread_join(worker, NULL));
  assert(!munmap(ptr, 1) && attempts == 2);
  assert(!sem_destroy(&resume) && !sem_destroy(&detaching));
  return 0;
}
