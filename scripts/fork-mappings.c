// Start children with __waffle_fork_call while another thread maps, syncs and
// unmaps the same file. scripts/fork-call-host.mts gives each child a copy of
// the memory. It also copies the small kernel below, so a child starts with the
// parent's mappings on both sides, as in Waffle.
#define _WASI_EMULATED_MMAN
#define _GNU_SOURCE
#define __WAFFLE_PROFILE_HOOKS_DEFINED
#include <errno.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdio.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#include <wasi/libc.h>
#include <wasi/waffle_fork_call.h>
#include <wasi/waffle_posix.h>

__attribute__((__import_module__("test"), __import_name__("wait_child"))) extern int
wait_child(pid_t pid);

enum { PAGE = 65536, COVER = 2 * PAGE, RW = PROT_READ | PROT_WRITE, FD = 40 };
enum { CHILDREN = 20, FAILED_IN_CHILD = 1, CHILD_STATUS = 7, MOMENT_NS = 1000000 };

#define require(condition)                                                     \
  do {                                                                         \
    if (!(condition)) {                                                        \
      dprintf(2, "%s:%d: %s (errno %d)\n", __func__, __LINE__, #condition,     \
              errno);                                                          \
      _exit(FAILED_IN_CHILD);                                                  \
    }                                                                          \
  } while (0)

// The only file has one copy. A call is under way while `working` is not zero.
static struct {
  void *base;
  void *shadow;
  int references;
} copy;
static atomic_int working;
static pthread_mutex_t kernel = PTHREAD_MUTEX_INITIALIZER;
static atomic_bool stop;

static void rest(void) {
  volatile int never_woken = 0;
  const struct timespec moment = {.tv_nsec = MOMENT_NS};
  __wasilibc_futex_wait(&never_woken, 0, CLOCK_MONOTONIC, &moment, 0);
}

static int add_reference(void *new_copy, void *twin) {
  if (copy.base && (copy.base != new_copy || copy.shadow != twin))
    return EAGAIN;
  copy.base = new_copy;
  copy.shadow = twin;
  copy.references++;
  return 0;
}

static bool drop_reference(void) {
  if (--copy.references)
    return false;
  copy.base = copy.shadow = NULL;
  return true;
}

__wasi_errno_t __waffle_mmap_shared_hook(uint32_t op, int fd, int64_t offset,
                                         uint32_t length, uint32_t prot,
                                         void *old, uint32_t old_length,
                                         void *new_copy, void *twin,
                                         uint32_t capacity,
                                         __waffle_mapping_t *out) {
  working++;
  if (op == __WAFFLE_SYNC)
    rest();
  require(!pthread_mutex_lock(&kernel));
  int error = 0;
  if (op == __WAFFLE_MAP && capacity)
    error = add_reference(new_copy, twin);
  *out = (__waffle_mapping_t){
      .bytes = COVER, .base = copy.base, .shadow = copy.shadow};
  if (op == __WAFFLE_UNMAP)
    out->released = drop_reference();
  require(!pthread_mutex_unlock(&kernel));
  working--;
  return error;
}

static char *map(size_t length) {
  char *p = mmap(NULL, length, RW, MAP_SHARED, FD, 0);
  require(p != MAP_FAILED);
  return p;
}

static void *use_once(void *argument) {
  char *p = map(PAGE);
  require(!msync(p, PAGE, MS_SYNC) && !munmap(p, PAGE));
  return argument;
}

static void *use_the_file(void *argument) {
  while (!stop) {
    use_once(NULL);
    rest();
  }
  return argument;
}

static int child(void *argument) {
  char *p = argument;
  // Nobody is left here who could finish a call of the other thread.
  require(!working);
  int others = copy.references - 2;
  require((others == 0 || others == 1) && p[PAGE] == 'p');
  // Only a second thread finds a lock that the fork left taken. It comes before
  // any call of this one, which would skip the lock and then free it.
  pthread_t thread;
  require(!pthread_create(&thread, NULL, use_once, NULL));
  require(!pthread_join(thread, NULL) && copy.references == others + 2);
  p[PAGE] = 'c';
  require(!msync(p, COVER, MS_SYNC) && map(PAGE) == p);
  require(!munmap(p + PAGE, PAGE) && !munmap(p, PAGE));
  require(mremap(p, PAGE, COVER, MREMAP_MAYMOVE) == p);
  require(!munmap(p, COVER));
  for (int left = others + 1; left; left--)
    require(copy.references == left && !munmap(p, PAGE));
  require(!copy.base && map(COVER) && copy.references == 1);
  return CHILD_STATUS;
}

int main(void) {
  char *p = map(COVER);
  require(map(PAGE) == p);
  p[PAGE] = 'p';
  pthread_t thread;
  require(!pthread_create(&thread, NULL, use_the_file, NULL));
  for (int i = 0; i < CHILDREN; i++) {
    pid_t pid = __waffle_fork_call(child, p);
    require(pid > 0 && wait_child(pid) == CHILD_STATUS);
    require(p[PAGE] == 'p');
  }
  stop = 1;
  require(!pthread_join(thread, NULL) && copy.references == 2);
  require(!munmap(p, COVER) && !munmap(p, PAGE) && !copy.base);
  puts("fork mappings ok");
}
