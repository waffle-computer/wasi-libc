// Emulated mappings use the same allocator and linear memory as the heap.
// Only writable shared file mappings hand the host a live range.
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
  memset(body, 0, map->rounded_len - map->requested_len + remaining);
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

  bool file = !(flags & MAP_ANON);
  bool shared = file && type == MAP_SHARED && (prot & PROT_WRITE);
  if (file && (offset < 0 || (offset & (PAGESIZE - 1)) ||
               (shared && offset != 0))) {
    errno = EINVAL;
    return MAP_FAILED;
  }

  size_t rounded_len = page_round(length);
  if (!rounded_len) {
    errno = ENOMEM;
    return MAP_FAILED;
  }

  // Allocate metadata first so registration cannot fail after attach.
  struct map *map = malloc(sizeof(*map));
  if (!map) {
    errno = ENOMEM;
    return MAP_FAILED;
  }
  int error = posix_memalign(&addr, PAGESIZE, rounded_len);
  if (error) {
    free(map);
    errno = error;
    return MAP_FAILED;
  }
  *map = (struct map){.addr = addr,
                      .requested_len = length,
                      .rounded_len = rounded_len,
                      .prot = prot,
                      .flags = flags,
                      .is_shared = shared};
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

int mprotect(void *addr, size_t length, int prot) {
  // Address must be page-aligned.
  size_t begin = (size_t)addr;
  if ((begin & (PAGESIZE - 1)) != 0) {
    errno = EINVAL;
    return -1;
  }

  // Length must not be big enough to wrap around.
  size_t end;
  if (__builtin_add_overflow(begin, length, &end)) {
    errno = ENOMEM;
    return -1;
  }

  // Range must be in bounds of linear memory.
  size_t memory_size = __builtin_wasm_memory_size(0) * PAGESIZE;
  if (end > memory_size) {
    errno = ENOMEM;
    return -1;
  }

  // Wasm cannot enforce page permissions. Accept read-only hints too.
  if (prot != PROT_READ && prot != (PROT_READ | PROT_WRITE)) {
    errno = ENOTSUP;
    return -1;
  }

  // Success!
  return 0;
}
