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
DECLARE_STRONG_LOCK(mappings_lock, static);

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
    ssize_t n = pread(fd, body, remaining, offset);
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

static int validate_memory_range(const void *addr, size_t length,
                                 bool require_aligned) {
  size_t begin = (size_t)addr;
  if (require_aligned && (begin & (PAGESIZE - 1)) != 0)
    return EINVAL;
  if (!addr && length > 0)
    return ENOMEM;

  size_t end;
  if (__builtin_add_overflow(begin, length, &end))
    return ENOMEM;

  uint64_t memory_size = (uint64_t)__builtin_wasm_memory_size(0) * PAGESIZE;
  if ((uint64_t)end > memory_size)
    return ENOMEM;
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

int mprotect(void *addr, size_t length, int prot) {
  int error = validate_memory_range(addr, length, true);
  if (error) {
    errno = error;
    return -1;
  }

  // Wasm cannot enforce page permissions. Accept read-only hints too.
  if (prot != PROT_READ && prot != (PROT_READ | PROT_WRITE)) {
    errno = ENOTSUP;
    return -1;
  }

  return 0;
}

int msync(void *addr, size_t length, int flags) {
  const int valid_flags = MS_ASYNC | MS_SYNC | MS_INVALIDATE;
  if ((flags & ~valid_flags) != 0 ||
      ((flags & MS_ASYNC) != 0 && (flags & MS_SYNC) != 0)) {
    errno = EINVAL;
    return -1;
  }

  int error = validate_memory_range(addr, length, true);
  if (error) {
    errno = error;
    return -1;
  }

  // Shared file mappings are already live in VFS; private/anon maps have no
  // backing writeback.
  return 0;
}

int madvise(void *addr, size_t length, int advice) {
  if (!valid_madvise_hint(advice)) {
    errno = EINVAL;
    return -1;
  }

  int error = validate_memory_range(addr, length, true);
  if (error) {
    errno = error;
    return -1;
  }

  return 0;
}

int posix_madvise(void *addr, size_t length, int advice) {
  if (!valid_posix_madvise_hint(advice))
    return EINVAL;

  return validate_memory_range(addr, length, false);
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
