// Emulated mappings use the same allocator and linear memory as the heap.
// Only writable shared file mappings hand the host a live range.
#define _GNU_SOURCE
#define _WASI_EMULATED_MMAN
#include <errno.h>
#include <limits.h>
#include <lock.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/types.h>
#include <unistd.h>
#ifdef __wasip1__
#include <wasi/waffle_cancel.h>
#include <wasi/waffle_posix.h>
#endif

struct map {
  struct map *next;
  void *addr;
  size_t requested_len;
  size_t rounded_len;
  int prot;
  int flags;
  uint32_t shared_mapping_id;
  bool is_shared;
};

static struct map *mappings;
#ifdef __wasm_atomics__
DECLARE_STRONG_LOCK(__waffle_mman_lock, __attribute__((__visibility__("hidden"))));
#define mappings_lock __waffle_mman_lock
#else
DECLARE_STRONG_LOCK(mappings_lock, static);
#endif

static void register_map(struct map *map) {
  STRONG_LOCK(mappings_lock);
  map->next = mappings;
  mappings = map;
  STRONG_UNLOCK(mappings_lock);
}

// Claim the whole mapping before detach. Never hold the list lock across
// host calls or allocator operations, and never dereference a caller's addr.
static struct map *take_map(void *addr, size_t rounded_len) {
  STRONG_LOCK(mappings_lock);
  struct map **link = &mappings;
  while (*link && (*link)->addr != addr)
    link = &(*link)->next;
  struct map *map = *link;
  if (map && map->rounded_len == rounded_len)
    *link = map->next;
  else
    map = NULL;
  STRONG_UNLOCK(mappings_lock);
  return map;
}

static size_t page_round(size_t length) {
  size_t padded;
  if (__builtin_add_overflow(length, PAGESIZE - 1, &padded))
    return 0;
  return padded & ~(PAGESIZE - 1);
}

static int read_snapshot(struct map *map, int fd, off_t offset) {
  char *body = map->addr;
  size_t remaining = map->requested_len;
  while (remaining) {
    ssize_t n = __pread_nocancel(fd, body, remaining, offset);
    if (n < 0 && errno == EINTR)
      continue;
    if (n < 0)
      return errno;
    if (n == 0)
      break;
    remaining -= (size_t)n;
    body += n;
    if (remaining && __builtin_add_overflow(offset, n, &offset))
      return EOVERFLOW;
  }
  // Clear both a short file's tail and the remainder of the final page.
  size_t tail = map->rounded_len - map->requested_len + remaining;
  if (tail)
    memset(body, 0, tail);
  return 0;
}

static int populate_map(struct map *map, int fd, off_t offset) {
  if (map->flags & MAP_ANON) {
    memset(map->addr, 0, map->rounded_len);
    return 0;
  }
  if (!map->is_shared)
    return read_snapshot(map, fd, offset);

#ifdef __wasip1__
  // The host fills the extent and switches the inode to this mapping. The
  // old view keeps its own ID until the caller unmaps it, even after close.
  if (__waffle_mmap_shared_attach_hook && __waffle_mmap_shared_detach_hook)
    return __waffle_mmap_shared_attach_hook(fd, map->addr, map->rounded_len,
                                            (uint64_t)offset,
                                            &map->shared_mapping_id);
#endif
  return ENOTSUP;
}

void *mmap(void *addr, size_t length, int prot, int flags, int fd,
           off_t offset) {
  const int unsupported = MAP_FIXED | MAP_NORESERVE | MAP_GROWSDOWN |
                          MAP_HUGETLB | MAP_FIXED_NOREPLACE;
  int type = flags & MAP_TYPE;
  if ((type != MAP_PRIVATE && type != MAP_SHARED) || (flags & unsupported) ||
      prot == PROT_NONE || (prot & PROT_EXEC) || !length) {
    errno = EINVAL;
    return MAP_FAILED;
  }

  struct map request = {.requested_len = length, .prot = prot, .flags = flags};
  bool file = !(request.flags & MAP_ANON);
  request.is_shared = file && type == MAP_SHARED && (request.prot & PROT_WRITE);
  if (file && (offset < 0 || (offset & (PAGESIZE - 1)) ||
               (request.is_shared && offset != 0))) {
    errno = EINVAL;
    return MAP_FAILED;
  }

  request.rounded_len = page_round(length);
  if (!request.rounded_len) {
    errno = ENOMEM;
    return MAP_FAILED;
  }

  // Allocate metadata first so registration cannot fail after attach.
  struct map *map = malloc(sizeof(*map));
  if (!map) {
    errno = ENOMEM;
    return MAP_FAILED;
  }
  int error = posix_memalign(&addr, PAGESIZE, request.rounded_len);
  if (error) {
    free(map);
    errno = error;
    return MAP_FAILED;
  }
  request.addr = addr;
  *map = request;
  error = populate_map(map, fd, offset);
  if (error) {
    free(addr);
    free(map);
    errno = error;
    return MAP_FAILED;
  }
  register_map(map);
  return addr;
}

int munmap(void *addr, size_t length) {
  size_t rounded_len = page_round(length);
  if (!addr || ((uintptr_t)addr & (PAGESIZE - 1)) || !rounded_len) {
    errno = EINVAL;
    return -1;
  }
  struct map *map = take_map(addr, rounded_len);
  if (!map) {
    errno = EINVAL;
    return -1;
  }

#ifdef __wasip1__
  if (map->is_shared) {
    int error = __waffle_mmap_shared_detach_hook(map->shared_mapping_id);
    if (error) {
      // The host may still reference this extent. Let the caller retry.
      register_map(map);
      errno = error;
      return -1;
    }
  }
#endif
  free(addr);
  free(map);
  return 0;
}

static struct map *find_map_at_locked(uintptr_t addr) {
  for (struct map *m = mappings; m; m = m->next) {
    uintptr_t start = (uintptr_t)m->addr;
    if (addr >= start && addr - start < m->rounded_len)
      return m;
  }
  return NULL;
}

static int check_mapped_range_locked(uintptr_t begin, size_t length,
                                     int (*check)(const struct map *, int),
                                     int arg) {
  size_t remaining = length;
  uintptr_t cur = begin;
  while (remaining > 0) {
    struct map *m = find_map_at_locked(cur);
    if (!m)
      return ENOMEM;
    int error = check ? check(m, arg) : 0;
    if (error)
      return error;
    size_t avail = m->rounded_len - (cur - (uintptr_t)m->addr);
    size_t step = avail < remaining ? avail : remaining;
    cur += step;
    remaining -= step;
  }
  return 0;
}

static void zero_private_anon_locked(uintptr_t begin, size_t length) {
  size_t remaining = length;
  uintptr_t cur = begin;
  while (remaining > 0) {
    struct map *m = find_map_at_locked(cur);
    if (!m)
      return;
    size_t avail = m->rounded_len - (cur - (uintptr_t)m->addr);
    size_t step = avail < remaining ? avail : remaining;
    if ((m->flags & MAP_ANON) && (m->flags & MAP_TYPE) == MAP_PRIVATE)
      memset((void *)cur, 0, step);
    cur += step;
    remaining -= step;
  }
}

static int check_msync_map(const struct map *m, int flags) {
  if ((m->flags & MAP_ANON) || (m->flags & MAP_TYPE) != MAP_SHARED)
    return 0;
  if (m->is_shared || (flags & MS_INVALIDATE) != 0)
    return ENOTSUP;
  return 0;
}

static int check_madvise_map(const struct map *m, int advice) {
  if (advice != MADV_DONTNEED)
    return 0;
  if (!(m->flags & MAP_ANON))
    return ENOTSUP;
  return 0;
}

static bool valid_madvise_hint(int advice) {
  switch (advice) {
  case MADV_NORMAL:
  case MADV_RANDOM:
  case MADV_SEQUENTIAL:
  case MADV_WILLNEED:
  case MADV_DONTNEED:
    return true;
  default:
    return false;
  }
}

static bool valid_posix_madvise_hint(int advice) {
  switch (advice) {
  case POSIX_MADV_NORMAL:
  case POSIX_MADV_RANDOM:
  case POSIX_MADV_SEQUENTIAL:
  case POSIX_MADV_WILLNEED:
  case POSIX_MADV_DONTNEED:
    return true;
  default:
    return false;
  }
}

static int validate_aligned_span(const void *addr, size_t length,
                                 size_t *rounded_out) {
  uintptr_t begin = (uintptr_t)addr;
  size_t rounded_len = page_round(length);
  size_t end;
  if (!addr || !rounded_len || __builtin_add_overflow(begin, rounded_len, &end))
    return ENOMEM;
  *rounded_out = rounded_len;
  return 0;
}

int mprotect(void *addr, size_t length, int prot) {
  uintptr_t begin = (uintptr_t)addr;
  if ((begin & (PAGESIZE - 1)) != 0) {
    errno = EINVAL;
    return -1;
  }

  // Wasm cannot enforce page permissions. Accept read-only hints too.
  if (prot != PROT_READ && prot != (PROT_READ | PROT_WRITE)) {
    errno = ENOTSUP;
    return -1;
  }

  if (length == 0)
    return 0;

  size_t end;
  if (!addr || __builtin_add_overflow(begin, length, &end)) {
    errno = ENOMEM;
    return -1;
  }

  uint64_t memory_size = (uint64_t)__builtin_wasm_memory_size(0) * PAGESIZE;
  if ((uint64_t)end > memory_size) {
    errno = ENOMEM;
    return -1;
  }

  return 0;
}

int msync(void *addr, size_t length, int flags) {
  __waffle_cancel_test_entry();
  const int valid_flags = MS_ASYNC | MS_SYNC | MS_INVALIDATE;
  if ((flags & ~valid_flags) != 0 ||
      ((flags & MS_ASYNC) != 0 && (flags & MS_SYNC) != 0)) {
    errno = EINVAL;
    return -1;
  }

  uintptr_t begin = (uintptr_t)addr;
  if ((begin & (PAGESIZE - 1)) != 0) {
    errno = EINVAL;
    return -1;
  }
  if (length == 0)
    return 0;

  size_t rounded_len;
  int error = validate_aligned_span(addr, length, &rounded_len);
  if (error) {
    errno = error;
    return -1;
  }

  STRONG_LOCK(mappings_lock);
  error = check_mapped_range_locked(begin, rounded_len, check_msync_map, flags);
  STRONG_UNLOCK(mappings_lock);
  if (error) {
    errno = error;
    return -1;
  }
  return 0;
}

int madvise(void *addr, size_t length, int advice) {
  uintptr_t begin = (uintptr_t)addr;
  if ((begin & (PAGESIZE - 1)) != 0 || !valid_madvise_hint(advice)) {
    errno = EINVAL;
    return -1;
  }
  if (length == 0)
    return 0;

  size_t rounded_len;
  int error = validate_aligned_span(addr, length, &rounded_len);
  if (error) {
    errno = error;
    return -1;
  }

  STRONG_LOCK(mappings_lock);
  error =
      check_mapped_range_locked(begin, rounded_len, check_madvise_map, advice);
  if (!error && advice == MADV_DONTNEED)
    zero_private_anon_locked(begin, rounded_len);
  STRONG_UNLOCK(mappings_lock);
  if (error) {
    errno = error;
    return -1;
  }
  return 0;
}

int posix_madvise(void *addr, size_t length, int advice) {
  if (!valid_posix_madvise_hint(advice))
    return EINVAL;
  if (length == 0)
    return 0;

  uintptr_t begin = (uintptr_t)addr;
  size_t end;
  if (!addr || __builtin_add_overflow(begin, length, &end))
    return ENOMEM;

  STRONG_LOCK(mappings_lock);
  int error = check_mapped_range_locked(begin, length, NULL, 0);
  STRONG_UNLOCK(mappings_lock);
  return error;
}

int mlock(const void *addr, size_t length) {
  (void)addr;
  (void)length;
  errno = ENOSYS;
  return -1;
}

int munlock(const void *addr, size_t length) {
  (void)addr;
  (void)length;
  errno = ENOSYS;
  return -1;
}
