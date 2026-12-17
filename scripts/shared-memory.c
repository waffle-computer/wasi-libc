// Run against stock WASI and the installed Waffle object with controlled
// runtime_fs replies. Only the stock guest needs a real /dev/shm preopen.
#define _GNU_SOURCE
#define _WASI_EMULATED_MMAN
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

enum { PAGE = 65536, RW = PROT_READ | PROT_WRITE, FILE_FD = 42 };
_Static_assert(MFD_CLOEXEC == 1 && MFD_ALLOW_SEALING == 2 &&
                   MFD_HUGETLB == 4 && MFD_NOEXEC_SEAL == 8 && MFD_EXEC == 16,
               "memfd flags");
_Static_assert(F_ADD_SEALS == 1033 && F_GET_SEALS == 1034, "seal commands");
_Static_assert(F_SEAL_SEAL == 1 && F_SEAL_SHRINK == 2 && F_SEAL_GROW == 4 &&
                   F_SEAL_WRITE == 8 && F_SEAL_FUTURE_WRITE == 16 &&
                   F_SEAL_EXEC == 32,
               "seal bits");

#define FAILS(call, result, error)                                             \
  do {                                                                         \
    errno = 0;                                                                 \
    assert((call) == (result) && errno == (error));                            \
  } while (0)

static void invalid_names(void) {
  const char *bad[] = {"", "/", "a/b", ".", "..", "///..", "/a/"};
  for (size_t i = 0; i < sizeof(bad) / sizeof(*bad); i++) {
    FAILS(shm_open(bad[i], O_RDWR, 0), -1, EINVAL);
    FAILS(shm_unlink(bad[i]), -1, EINVAL);
  }
  char name[NAME_MAX + 2];
  memset(name, 'x', sizeof(name) - 1);
  name[sizeof(name) - 1] = 0;
  FAILS(shm_open(name, O_RDWR, 0), -1, ENAMETOOLONG);
  FAILS(shm_unlink(name), -1, ENAMETOOLONG);
  name[250] = 0;
  FAILS(memfd_create(name, 0), -1, EINVAL);
  FAILS(memfd_create(NULL, 0), -1, EFAULT);
  FAILS(memfd_create("pool", 0x20U), -1, EINVAL);
  FAILS(fcntl(-1, F_GET_SEALS), -1, EBADF);
  FAILS(fcntl(-1, F_ADD_SEALS, F_SEAL_GROW), -1, EBADF);
}

static void anonymous_maps(void) {
  const int flags = MAP_PRIVATE | MAP_ANON;
  assert(PAGESIZE == PAGE);
  FAILS(mmap(NULL, 0, RW, flags, -1, 0), MAP_FAILED, EINVAL);
  FAILS(mmap(NULL, SIZE_MAX, RW, flags, -1, 0), MAP_FAILED, ENOMEM);
  FAILS(mmap(NULL, 1, PROT_NONE, flags, -1, 0), MAP_FAILED, EINVAL);
  FAILS(mmap(NULL, 1, RW, flags | MAP_FIXED, -1, 0), MAP_FAILED, EINVAL);
  FAILS(mmap(NULL, 1, RW, MAP_SHARED, FILE_FD, 1), MAP_FAILED, EINVAL);
  FAILS(mmap(NULL, 1, RW, MAP_SHARED, FILE_FD, PAGE), MAP_FAILED, EINVAL);
  FAILS(mmap(NULL, 1, PROT_READ, MAP_PRIVATE, FILE_FD, -1), MAP_FAILED, EINVAL);

  char *p = mmap(NULL, PAGE + 1, RW, flags, -1, 0);
  assert(p != MAP_FAILED && (uintptr_t)p % PAGE == 0);
  memset(p, 'x', 2 * PAGE);
  FAILS(munmap(NULL, 1), -1, EINVAL);
  FAILS(munmap(p, 0), -1, EINVAL);
  FAILS(munmap(p, SIZE_MAX), -1, EINVAL);
  FAILS(munmap(p + 1, PAGE + 1), -1, EINVAL);
  FAILS(munmap(p + PAGE, PAGE), -1, EINVAL);
  FAILS(munmap(p, PAGE), -1, EINVAL);
  FAILS(munmap(p, 3 * PAGE), -1, EINVAL);
  void *beyond_limit = (void *)(uintptr_t)0x40000000;
  assert(!mprotect(p, PAGE, PROT_READ));
  assert(!mprotect(p, PAGE, RW));
  assert(!mprotect(beyond_limit, 0, RW));
  FAILS(mprotect(p + 1, PAGE, RW), -1, EINVAL);
  FAILS(mprotect(NULL, PAGE, RW), -1, ENOMEM);
  FAILS(mprotect(p, SIZE_MAX, RW), -1, ENOMEM);
  FAILS(mprotect(p, PAGE, PROT_NONE), -1, ENOTSUP);

  assert(!msync(p, 2 * PAGE, MS_SYNC));
  assert(!msync(p, PAGE, MS_ASYNC));
  assert(!msync(p + PAGE, PAGE, MS_SYNC | MS_INVALIDATE));
  assert(!msync(p, PAGE, MS_INVALIDATE));
  assert(!msync(p, PAGE, 0));
  assert(!msync(p, 0, MS_SYNC));
  assert(!msync(NULL, 0, MS_SYNC));
  assert(!msync(beyond_limit, 0, MS_SYNC));
  FAILS(msync(p + 1, PAGE, MS_SYNC), -1, EINVAL);
  FAILS(msync(p + 1, 0, MS_SYNC), -1, EINVAL);
  FAILS(msync(p, PAGE, MS_ASYNC | MS_SYNC), -1, EINVAL);
  FAILS(msync(p, PAGE, 0x100), -1, EINVAL);
  FAILS(msync(NULL, PAGE, MS_SYNC), -1, ENOMEM);
  FAILS(msync(p, SIZE_MAX, MS_SYNC), -1, ENOMEM);
  FAILS(msync(beyond_limit, PAGE, MS_SYNC), -1, ENOMEM);
  FAILS(msync(p, 3 * PAGE, MS_SYNC), -1, ENOMEM);

  const int madv_advisory[] = {MADV_NORMAL, MADV_RANDOM, MADV_SEQUENTIAL,
                               MADV_WILLNEED};
  for (size_t i = 0; i < sizeof(madv_advisory) / sizeof(*madv_advisory); i++)
    assert(!madvise(p, 2 * PAGE, madv_advisory[i]));
  assert(!madvise(p, 0, MADV_NORMAL));
  assert(!madvise(NULL, 0, MADV_NORMAL));
  assert(!madvise(beyond_limit, 0, MADV_NORMAL));
  FAILS(madvise(p + 1, PAGE, MADV_NORMAL), -1, EINVAL);
  FAILS(madvise(p + 1, 0, MADV_NORMAL), -1, EINVAL);
  FAILS(madvise(p, PAGE, MADV_REMOVE), -1, EINVAL);
  FAILS(madvise(p, PAGE, MADV_DONTFORK), -1, EINVAL);
  FAILS(madvise(p, PAGE, 999), -1, EINVAL);
  FAILS(madvise(NULL, PAGE, MADV_NORMAL), -1, ENOMEM);
  FAILS(madvise(p, SIZE_MAX, MADV_NORMAL), -1, ENOMEM);
  FAILS(madvise(beyond_limit, PAGE, MADV_NORMAL), -1, ENOMEM);

  // POSIX_MADV_DONTNEED is advisory and preserves bytes and errno.
  p[0] = 42;
  p[PAGE] = 99;
  const int pmadv_ok[] = {POSIX_MADV_NORMAL, POSIX_MADV_RANDOM,
                          POSIX_MADV_SEQUENTIAL, POSIX_MADV_WILLNEED,
                          POSIX_MADV_DONTNEED};
  for (size_t i = 0; i < sizeof(pmadv_ok) / sizeof(*pmadv_ok); i++) {
    errno = EAGAIN;
    assert(posix_madvise(p + 13, PAGE, pmadv_ok[i]) == 0 && errno == EAGAIN);
  }
  assert(p[0] == 42 && p[PAGE] == 99);
  errno = EAGAIN;
  assert(posix_madvise(p + 13, 0, POSIX_MADV_NORMAL) == 0 && errno == EAGAIN);
  errno = EAGAIN;
  assert(posix_madvise(NULL, 0, POSIX_MADV_NORMAL) == 0 && errno == EAGAIN);
  errno = EAGAIN;
  assert(posix_madvise((void *)(uintptr_t)0x40000001, 0, POSIX_MADV_NORMAL) ==
             0 &&
         errno == EAGAIN);
  errno = EAGAIN;
  assert(posix_madvise(p, PAGE, 999) == EINVAL && errno == EAGAIN);
  errno = EAGAIN;
  assert(posix_madvise(NULL, PAGE, POSIX_MADV_NORMAL) == ENOMEM &&
         errno == EAGAIN);
  errno = EAGAIN;
  assert(posix_madvise(p, SIZE_MAX, POSIX_MADV_NORMAL) == ENOMEM &&
         errno == EAGAIN);
  errno = EAGAIN;
  assert(posix_madvise(p + PAGE + 1, PAGE, POSIX_MADV_NORMAL) == ENOMEM &&
         errno == EAGAIN);

  // Linux MADV_DONTNEED on private anonymous pages zeros the rounded page range
  // without disturbing untouched pages.
  assert(!madvise(p, 1, MADV_DONTNEED));
  for (size_t i = 0; i < PAGE; i++)
    assert(p[i] == 0);
  assert(p[PAGE] == 99);

  FAILS(mlock(p, PAGE), -1, ENOSYS);
  FAILS(munlock(p, PAGE), -1, ENOSYS);

  assert(!munmap(p, PAGE + 1));
  // Unmapped ranges fail with ENOMEM after munmap.
  FAILS(msync(p, PAGE, MS_SYNC), -1, ENOMEM);
  FAILS(madvise(p, PAGE, MADV_NORMAL), -1, ENOMEM);
  errno = EAGAIN;
  assert(posix_madvise(p, PAGE, POSIX_MADV_NORMAL) == ENOMEM &&
         errno == EAGAIN);
  FAILS(munmap(p, PAGE + 1), -1, EINVAL);

  p = mmap(NULL, PAGE + 1, RW, MAP_SHARED | MAP_ANON, -1, 0);
  assert(p != MAP_FAILED && (uintptr_t)p % PAGE == 0);
  for (size_t i = 0; i < 2 * PAGE; i++)
    assert(!p[i]);
  // Shared anonymous mappings preserve bytes on MADV_DONTNEED and accept msync.
  p[0] = 77;
  assert(!msync(p, 2 * PAGE, MS_SYNC));
  assert(!madvise(p, PAGE, MADV_DONTNEED));
  assert(p[0] == 77);
  assert(!munmap(p, 2 * PAGE));
}

#ifndef WITH_PROFILE
static void stock_files(void) {
  FAILS(memfd_create("pool", MFD_CLOEXEC), -1, ENOSYS);
  FAILS(memfd_create("pool", MFD_HUGETLB), -1, ENOSYS);
  FAILS(memfd_create("pool", MFD_NOEXEC_SEAL), -1, ENOSYS);
  int fd = shm_open("///keymap", O_CREAT | O_EXCL | O_RDWR, 0600);
  assert(fd >= 0);
  assert(!shm_unlink("keymap"));
  FAILS(shm_open("/keymap", O_RDONLY, 0), -1, ENOENT);
  FAILS(fcntl(fd, F_GET_SEALS), -1, EINVAL);
  FAILS(fcntl(fd, F_ADD_SEALS, F_SEAL_WRITE), -1, EINVAL);
  FAILS(mmap(NULL, 1, RW, MAP_SHARED, fd, 0), MAP_FAILED, ENOTSUP);
  assert(ftruncate(fd, PAGE) == 0);
  assert(pwrite(fd, "keymap", 6, PAGE) == 6);
  assert(lseek(fd, 2, SEEK_SET) == 2);
  char *p = mmap(NULL, 17, PROT_READ, MAP_PRIVATE, fd, PAGE);
  assert(p != MAP_FAILED && (uintptr_t)p % PAGE == 0);
  assert(!memcmp(p, "keymap", 6));
  for (size_t i = 6; i < PAGE; i++)
    assert(!p[i]);
  assert(!munmap(p, PAGE));

  p = mmap(NULL, 3, PROT_READ, MAP_SHARED, fd, PAGE);
  assert(p != MAP_FAILED && !memcmp(p, "key", 3) && !p[3]);
  assert(!msync(p, PAGE, MS_SYNC));
  FAILS(msync(p, PAGE, MS_SYNC | MS_INVALIDATE), -1, ENOTSUP);
  FAILS(madvise(p, PAGE, MADV_DONTNEED), -1, ENOTSUP);
  assert(!memcmp(p, "key", 3));
  assert(lseek(fd, 0, SEEK_CUR) == 2);
  assert(!close(fd));
  assert(!munmap(p, 3));
  // The guest has a 32 MiB limit. Leaking failed snapshots would exhaust it.
  for (int i = 0; i < 64; i++)
    FAILS(mmap(NULL, 1 << 20, PROT_READ, MAP_PRIVATE, fd, 0), MAP_FAILED,
          EBADF);
}
#else
static uint32_t seals;
static int creates;

uint32_t __wrap___waffle_runtime_fs_memfd_create(const char *name, uint32_t len,
                                                 uint32_t flags, uint32_t *fd) {
  assert(len == strlen(name));
  if (++creates == 1) {
    assert(len == 249 && !flags);
    return EMFILE;
  }
  assert(!strcmp(name, "pool") && flags == (MFD_CLOEXEC | MFD_ALLOW_SEALING));
  *fd = FILE_FD;
  return 0;
}

uint32_t __wrap___waffle_runtime_fs_fd_add_seals(uint32_t fd, uint32_t bits) {
  assert(fd == FILE_FD);
  if (seals & F_SEAL_SEAL)
    return EPERM;
  seals |= bits;
  return 0;
}

uint32_t __wrap___waffle_runtime_fs_fd_get_seals(uint32_t fd, uint32_t *out) {
  if (fd != FILE_FD)
    return EBADF;
  *out = seals;
  return 0;
}

static void descriptors(void) {
  char name[250];
  memset(name, 'a', 249);
  name[249] = 0;
  FAILS(memfd_create(name, 0), -1, EMFILE);
  int fd = memfd_create("pool", MFD_CLOEXEC | MFD_ALLOW_SEALING);
  assert(fd == FILE_FD && creates == 2);
  assert(!fcntl(fd, F_GET_SEALS));
  int bits = F_SEAL_SHRINK | F_SEAL_SEAL;
  assert(!fcntl(fd, F_ADD_SEALS, bits));
  assert(fcntl(fd, F_GET_SEALS) == bits);
  FAILS(fcntl(fd, F_ADD_SEALS, F_SEAL_WRITE), -1, EPERM);
  FAILS(fcntl(fd + 1, F_GET_SEALS), -1, EBADF);
}

static int reads;
// mmap reads a private file mapping without a cancellation point.
ssize_t __wrap___pread_nocancel(int fd, void *buf, size_t len, off_t offset) {
  assert(fd == FILE_FD && offset + len == 4 && len >= 2);
  if (!reads++) {
    errno = EINTR;
    return -1;
  }
  memcpy(buf, &"abcd"[offset], 2);
  return 2;
}

// Zero is a valid opaque ID. Each successful attach lends the host a new
// extent, and the caller alone decides when to drop the previous one.
enum { FIRST = 0, SECOND = 1, VIEWS = 2 };
static char *views[VIEWS];
static int attached, detached, released, detach_error, attach_error;
static void *failed_extent;
static char saved_prefix;

uint32_t __wrap___waffle_runtime_fs_mmap_shared_attach(uint32_t fd, void *addr,
                                                       uint32_t len,
                                                       uint64_t offset,
                                                       uint32_t *id) {
  assert(fd == FILE_FD && !offset && !((uintptr_t)addr % PAGE));
  assert(attached < VIEWS && len == (attached + 1) * PAGE);
  if (attach_error) {
    failed_extent = addr;
    return attach_error;
  }
  memset(addr, 0, len);
  if (attached == SECOND && views[FIRST])
    memcpy(addr, views[FIRST], PAGE);
  if (attached == SECOND && !views[FIRST])
    *(char *)addr = saved_prefix;
  *id = attached;
  views[attached++] = addr;
  return 0;
}

uint32_t __wrap___waffle_runtime_fs_mmap_shared_detach(uint32_t id) {
  assert(id == detached && id < attached && views[id]);
  if (detach_error)
    return detach_error;
  if (id == FIRST && attached == 1)
    saved_prefix = views[id][0];
  detached++;
  return 0;
}

void __real_free(void *);
void __wrap_free(void *ptr) {
  if (ptr && ptr == failed_extent)
    failed_extent = NULL;
  if (ptr && released < attached && ptr == views[released]) {
    assert(detached > released);
    views[released++] = NULL;
  }
  __real_free(ptr);
}

static void shared_files(void) {
  char *p = mmap(NULL, 4, PROT_READ, MAP_PRIVATE, FILE_FD, 0);
  assert(p != MAP_FAILED && reads == 3 && !memcmp(p, "abcd", 4));
  assert(!msync(p, PAGE, MS_SYNC));
  assert(!madvise(p, PAGE, MADV_SEQUENTIAL));
  FAILS(madvise(p, PAGE, MADV_DONTNEED), -1, ENOTSUP);
  assert(!memcmp(p, "abcd", 4));
  assert(!munmap(p, 4));

  char *old = mmap(NULL, PAGE - 1, RW, MAP_SHARED, FILE_FD, 0);
  assert(old != MAP_FAILED && old == views[FIRST]);
  old[0] = 'x';
  FAILS(msync(old, PAGE, MS_SYNC), -1, ENOTSUP);
  assert(!madvise(old, PAGE, MADV_SEQUENTIAL));
  FAILS(madvise(old, PAGE, MADV_DONTNEED), -1, ENOTSUP);
  assert(old[0] == 'x');
  errno = EAGAIN;
  assert(posix_madvise(old + 1, PAGE - 1, POSIX_MADV_WILLNEED) == 0 &&
         errno == EAGAIN);
  attach_error = ENOSPC;
  FAILS(mmap(NULL, PAGE + 1, RW, MAP_SHARED, FILE_FD, 0), MAP_FAILED, ENOSPC);
  assert(!failed_extent && attached == 1 && !detached && !released);
  assert(old[0] == 'x');
  attach_error = 0;
  char *next = mmap(NULL, PAGE + 1, RW, MAP_SHARED, FILE_FD, 0);
  assert(next != MAP_FAILED && next == views[SECOND] && next != old);
  assert(next[0] == 'x' && !next[PAGE]);
  next[0] = 'y';
  // Superseded and active shared file views cannot prove host liveness here;
  // both report ENOTSUP on msync and preserve active view bytes.
  old[0] = 'w';
  FAILS(msync(old, PAGE, MS_SYNC), -1, ENOTSUP);
  FAILS(msync(next, 2 * PAGE, MS_SYNC), -1, ENOTSUP);
  assert(next[0] == 'y');
  assert(!munmap(old, PAGE) && released == 1 && next[0] == 'y');
  FAILS(munmap(next, PAGE), -1, EINVAL);
  detach_error = EBUSY;
  FAILS(munmap(next, PAGE + 1), -1, EBUSY);
  assert(released == 1 && next[0] == 'y');
  detach_error = 0;
  assert(!munmap(next, 2 * PAGE));
  assert(detached == VIEWS && released == VIEWS);
}

// Cursor pools can also drop their only view before growing.
static void unmap_before_growth(void) {
  attached = detached = released = 0;
  char *p = mmap(NULL, PAGE, RW, MAP_SHARED, FILE_FD, 0);
  assert(p != MAP_FAILED);
  p[0] = 'z';
  assert(!munmap(p, PAGE));
  p = mmap(NULL, 2 * PAGE, RW, MAP_SHARED, FILE_FD, 0);
  assert(p != MAP_FAILED && p[0] == 'z' && !p[PAGE]);
  assert(!munmap(p, 2 * PAGE));
  assert(detached == VIEWS && released == VIEWS);
}
#endif

int main(void) {
  invalid_names();
  anonymous_maps();
#ifdef WITH_PROFILE
  descriptors();
  shared_files();
  unmap_before_growth();
#else
  stock_files();
#endif
  return 0;
}
