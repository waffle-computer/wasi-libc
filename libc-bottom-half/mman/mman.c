// Emulated mappings use the same allocator and linear memory as the heap.
// Each shared request keeps its original address and length, even after holes.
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
#include <time.h>
#include <unistd.h>
#include <wasi/libc.h>
#include <wasi/waffle_cancel.h>
#ifdef __wasip1__
#include <wasi/waffle_posix.h>
#endif

// What a request still has of a shared page.
enum page_state { GONE, READABLE, WRITABLE };

struct map {
  struct map *next;
  struct map *batch_next;
  struct allocation *copy;
  void *addr;
  size_t rounded_len;
  size_t live;
  // The length that the host knows. It leads the host to the last part of the
  // allocation, so a shared request that shrinks keeps it.
  size_t extent;
  int flags;
  // A page_state for each 64 KiB shared page. No allocation on a partial
  // munmap.
  unsigned char pages[];
};

static struct map *mappings;
#ifdef __wasm_atomics__
DECLARE_STRONG_LOCK(__waffle_mman_lock,
                    __attribute__((__visibility__("hidden"))));
#define mappings_lock __waffle_mman_lock
#else
DECLARE_STRONG_LOCK(mappings_lock, static);
#endif

// A request can start inside a whole-part allocation.
// The host counts the requests. Only its last release retires the allocation.
struct allocation {
  struct allocation *next;
  void *base;
  void *shadow;
  size_t bytes;
  // What the host was last told. A page's own state can be stricter.
  int prot;
  // Claimed by one operation, from before its host call until its result is
  // in these records. Nobody waits for a claim while holding another.
  bool busy;
};

static struct allocation *allocations;

static struct allocation **allocation_link(void *base) {
  struct allocation **link = &allocations;
  while (*link && (*link)->base != base)
    link = &(*link)->next;
  return link;
}

static void release_allocation(struct allocation *a) {
  free(a->shadow);
  free(a->base);
  free(a);
}

#ifdef _REENTRANT
// Every released claim advances this count and wakes all who wait for one.
static volatile int releases;

static void wake_waiters_locked(void) {
  __atomic_fetch_add(&releases, 1, __ATOMIC_SEQ_CST);
  __wasilibc_futex_wake(&releases, __WASILIBC_FUTEX_WAKE_ALL, 0);
}

static void await_release_locked(void) {
  int seen = releases;
  STRONG_UNLOCK(mappings_lock);
  __wasilibc_futex_wait(&releases, seen, CLOCK_REALTIME, NULL, 0);
  STRONG_LOCK(mappings_lock);
}
#else
static void wake_waiters_locked(void) {}

// Only a signal handler that interrupted the claim gets here. These calls are
// not async-signal-safe, and nobody else could end the wait.
static void await_release_locked(void) { __builtin_trap(); }
#endif

static void release_locked(struct allocation *a) {
  a->busy = false;
  wake_waiters_locked();
}

static bool claimed_locked(void *base) {
  struct allocation *a = *allocation_link(base);
  return a && a->busy;
}

// Wait until nobody claims the copy at `base`. The lock is free meanwhile, so
// the caller holds no claim and looks its request up again afterwards. The
// copy itself can be gone by then.
static void await_locked(void *base) {
  while (claimed_locked(base))
    await_release_locked();
}

// The threaded fork holds mappings_lock while testing this count. It must
// never copy a claim whose owning thread will be absent in the child.
#ifdef __wasm_atomics__
__attribute__((__visibility__("hidden"))) unsigned __waffle_mman_pending;
static inline void begin_change_locked(void) { __waffle_mman_pending++; }
static inline void end_change_locked(void) { __waffle_mman_pending--; }
#else
static inline void begin_change_locked(void) {}
static inline void end_change_locked(void) {}
#endif

static void complete_change(void) {
  STRONG_LOCK(mappings_lock);
  end_change_locked();
  STRONG_UNLOCK(mappings_lock);
}

static void register_locked(struct map *map) {
  map->next = mappings;
  mappings = map;
}

static void retire_locked(struct map *map, bool released) {
  struct map **link = &mappings;
  while (*link != map)
    link = &(*link)->next;
  *link = map->next;
  if (!map->copy)
    return;
  release_locked(map->copy);
  if (released)
    *allocation_link(map->copy->base) = map->copy->next;
}

static bool contains(const struct map *map, uintptr_t addr, size_t length) {
  uintptr_t start = (uintptr_t)map->addr;
  return addr >= start && length <= map->rounded_len &&
         addr - start <= map->rounded_len - length;
}

static size_t page_index(const struct map *map, uintptr_t addr) {
  return (addr - (uintptr_t)map->addr) / PAGESIZE;
}

#include "shared.h"

static size_t page_round(size_t length) {
  size_t padded;
  if (__builtin_add_overflow(length, PAGESIZE - 1, &padded))
    return 0;
  return padded & ~(PAGESIZE - 1);
}

static int read_snapshot(struct map *map, int fd, off_t offset, size_t length) {
  char *body = map->addr;
  size_t remaining = length;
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
  size_t tail = map->rounded_len - length + remaining;
  if (tail)
    memset(body, 0, tail);
  return 0;
}

static struct map *new_request(size_t rounded_len, int flags) {
  size_t pages = (flags & MAP_TYPE) == MAP_SHARED ? rounded_len / PAGESIZE : 0;
  struct map *map = calloc(1, sizeof(*map) + pages);
  if (!map)
    return NULL;
  map->flags = flags;
  map->rounded_len = map->live = map->extent = rounded_len;
  return map;
}

static int map_private(struct map *map, int fd, off_t offset, size_t length,
                       void **result) {
  int error = posix_memalign(&map->addr, PAGESIZE, map->rounded_len);
  if (error)
    return error;
  if (map->flags & MAP_ANON)
    memset(map->addr, 0, map->rounded_len);
  else
    error = read_snapshot(map, fd, offset, length);
  if (error) {
    free(map->addr);
    return error;
  }
  *result = map->addr;
  STRONG_LOCK(mappings_lock);
  register_locked(map);
  STRONG_UNLOCK(mappings_lock);
  return 0;
}

static void *map_error(int error) {
  errno = error;
  return MAP_FAILED;
}

static int status(int error) {
  if (!error)
    return 0;
  errno = error;
  return -1;
}

void *mmap(void *addr, size_t length, int prot, int flags, int fd,
           off_t offset) {
  const int unsupported = MAP_FIXED | MAP_NORESERVE | MAP_GROWSDOWN |
                          MAP_HUGETLB | MAP_FIXED_NOREPLACE;
  int type = flags & MAP_TYPE;
  if ((type != MAP_PRIVATE && type != MAP_SHARED) || (flags & unsupported) ||
      !prot || (prot & ~(PROT_READ | PROT_WRITE)) || !length)
    return map_error(EINVAL);
  if (!(flags & MAP_ANON) && (offset < 0 || (offset & (PAGESIZE - 1))))
    return map_error(EINVAL);
  size_t rounded = page_round(length);
  if (!rounded)
    return map_error(ENOMEM);
  struct map *map = new_request(rounded, flags);
  if (!map)
    return map_error(ENOMEM);

  int error = ENOTSUP;
  if (type == MAP_PRIVATE)
    error = map_private(map, fd, offset, length, &addr);
#ifdef __wasip1__
  if (type == MAP_SHARED) {
    STRONG_LOCK(mappings_lock);
    begin_change_locked();
    STRONG_UNLOCK(mappings_lock);
    error = map_shared(map, fd, offset, prot, &addr);
    complete_change();
  }
#endif
  if (!error)
    return addr;
  free(map);
  return map_error(error);
}

static size_t live_bytes(const struct map *map, uintptr_t addr, size_t length) {
  if (map->live == map->rounded_len)
    return length;
  size_t first = page_index(map, addr);
  size_t bytes = 0;
  for (size_t i = 0; i < length / PAGESIZE; i++)
    if (map->pages[first + i] != GONE)
      bytes += PAGESIZE;
  return bytes;
}

// Prefer the actual request over a larger alias covering the same address.
// A private allocation continues to require a whole-range unmap.
static struct map *request_locked(void *addr, size_t length, bool partial) {
  struct map *candidate = NULL;
  for (struct map *map = mappings; map; map = map->next) {
    if (!contains(map, (uintptr_t)addr, length))
      continue;
    bool exact = map->addr == addr && map->rounded_len == length;
    if (exact && map->live == length)
      return map;
    if (!partial || !map->copy || !live_bytes(map, (uintptr_t)addr, length))
      continue;
    if (exact || !candidate || map->live < candidate->live)
      candidate = map;
  }
  return candidate;
}

// Another thread can change or drop the request during a wait. Look it up
// again each time.
static struct map *idle_request_locked(void *addr, size_t length,
                                       bool partial) {
  for (;;) {
    struct map *map = request_locked(addr, length, partial);
    if (!map || !map->copy || !map->copy->busy)
      return map;
    await_locked(map->copy->base);
  }
}

int munmap(void *addr, size_t length) {
  size_t rounded = page_round(length);
  if (!addr || ((uintptr_t)addr & (PAGESIZE - 1)) || !rounded)
    return status(EINVAL);

  STRONG_LOCK(mappings_lock);
  struct map *map = idle_request_locked(addr, rounded, true);
  if (!map) {
    STRONG_UNLOCK(mappings_lock);
    return status(EINVAL);
  }
  if (!map->copy) {
    retire_locked(map, false);
    STRONG_UNLOCK(mappings_lock);
    free(addr);
    free(map);
    return 0;
  }
  size_t drop = live_bytes(map, (uintptr_t)addr, rounded);
  if (map->live > drop) {
    memset(map->pages + page_index(map, (uintptr_t)addr), GONE,
           rounded / PAGESIZE);
    map->live -= drop;
    STRONG_UNLOCK(mappings_lock);
    return 0;
  }
  // Leave the last pages live until the host has dropped this reference.
  map->copy->busy = true;
  begin_change_locked();
  STRONG_UNLOCK(mappings_lock);
  bool released = false;
  int error = ENOTSUP;
#ifdef __wasip1__
  error = finish_shared(map, __WAFFLE_UNMAP, &released);
#endif
  STRONG_LOCK(mappings_lock);
  if (error)
    release_locked(map->copy);
  else
    retire_locked(map, released);
  STRONG_UNLOCK(mappings_lock);
  if (released)
    release_allocation(map->copy);
  if (!error)
    free(map);
  complete_change();
  return status(error);
}

#ifdef __wasip1__
static int resize_private(struct map *old, size_t length, bool may_move,
                          void **result) {
  if (length <= old->rounded_len) {
    old->rounded_len = old->live = length;
    *result = old->addr;
    return 0;
  }
  if (!may_move)
    return ENOMEM;
  // A private file snapshot has no handle from which to read new pages.
  if (!(old->flags & MAP_ANON))
    return ENOTSUP;
  int error = posix_memalign(result, PAGESIZE, length);
  if (error)
    return error;
  memcpy(*result, old->addr, old->rounded_len);
  memset((char *)*result + old->rounded_len, 0, length - old->rounded_len);
  free(old->addr);
  old->addr = *result;
  old->rounded_len = old->live = length;
  return 0;
}

static int remap_private_locked(struct map *old, size_t length, bool may_move,
                                void **result) {
  retire_locked(old, false);
  begin_change_locked();
  STRONG_UNLOCK(mappings_lock);
  int error = resize_private(old, length, may_move, result);
  STRONG_LOCK(mappings_lock);
  register_locked(old);
  end_change_locked();
  return error;
}

// Returns EAGAIN after a wait, when the request has to be looked up again.
static int remap_shared_locked(struct map *old, size_t length, bool may_move,
                               void **result) {
  if (length <= old->extent) {
    resize_in_place_locked(old, length);
    *result = old->addr;
    return 0;
  }
  struct allocation *source = old->copy;
  struct change c = {.op = __WAFFLE_REMAP,
                     .fd = -1,
                     .old = old,
                     .length = length,
                     .prot = source->prot,
                     .may_move = may_move};
  source->busy = true;
  begin_change_locked();
  STRONG_UNLOCK(mappings_lock);
  struct map *map = new_request(length, old->flags);
  int error = map ? map_or_remap(map, &c, result) : ENOMEM;
  if (error)
    free(map);
  STRONG_LOCK(mappings_lock);
  if (error)
    release_locked(source);
  end_change_locked();
  if (!c.blocked)
    return error;
  await_locked(c.blocked);
  return EAGAIN;
}

void *mremap(void *addr, size_t old_len, size_t new_len, int flags, ...) {
  size_t before = page_round(old_len);
  if (!addr || ((uintptr_t)addr & (PAGESIZE - 1)) || !before || !new_len ||
      (flags & ~MREMAP_MAYMOVE))
    return map_error(EINVAL);
  size_t after = page_round(new_len);
  if (!after)
    return map_error(ENOMEM);

  bool may_move = flags & MREMAP_MAYMOVE;
  void *result;
  int error;
  STRONG_LOCK(mappings_lock);
  do {
    struct map *old = idle_request_locked(addr, before, false);
    if (!old)
      error = EFAULT;
    else if (old->copy)
      error = remap_shared_locked(old, after, may_move, &result);
    else
      error = remap_private_locked(old, after, may_move, &result);
  } while (error == EAGAIN);
  STRONG_UNLOCK(mappings_lock);
  return error ? map_error(error) : result;
}
#endif

static struct map *find_map_at_locked(uintptr_t addr) {
  for (struct map *m = mappings; m; m = m->next) {
    if (!contains(m, addr, 1))
      continue;
    if (m->live == m->rounded_len || m->pages[page_index(m, addr)] != GONE)
      return m;
  }
  return NULL;
}

static size_t available(const struct map *map, uintptr_t addr) {
  if (map->live != map->rounded_len)
    return PAGESIZE - (addr & (PAGESIZE - 1));
  return map->rounded_len - (addr - (uintptr_t)map->addr);
}

// A representative of each distinct copy in a range, all claimed at once.
struct batch {
  struct map *first;
  // The copy that somebody else claims.
  void *blocked;
};

static int claim_copy(struct batch *batch, struct map *map) {
  if (!map->copy)
    return 0;
  for (struct map *m = batch->first; m; m = m->batch_next)
    if (m->copy == map->copy)
      return 0;
  if (map->copy->busy) {
    batch->blocked = map->copy->base;
    return EBUSY;
  }
  map->copy->busy = true;
  map->batch_next = batch->first;
  batch->first = map;
  return 0;
}

static void release_batch_locked(struct batch *batch) {
  while (batch->first) {
    struct map *map = batch->first;
    batch->first = map->batch_next;
    map->batch_next = NULL;
    release_locked(map->copy);
  }
}

static int check_mapped_range_locked(uintptr_t cur, size_t remaining,
                                     struct batch *batch, int advice) {
  while (remaining) {
    struct map *m = find_map_at_locked(cur);
    if (!m)
      return ENOMEM;
    if (advice == MADV_DONTNEED && !(m->flags & MAP_ANON))
      return ENOTSUP;
    int error = batch ? claim_copy(batch, m) : 0;
    if (error)
      return error;
    size_t avail = available(m, cur);
    size_t step = avail < remaining ? avail : remaining;
    cur += step;
    remaining -= step;
  }
  return 0;
}

// Claim every copy in the range or none. A wait for one copy never keeps
// another from a thread that needs both.
static int claim_range_locked(uintptr_t begin, size_t length,
                              struct batch *batch) {
  for (;;) {
    int error = check_mapped_range_locked(begin, length, batch, MADV_NORMAL);
    if (!error)
      return 0;
    release_batch_locked(batch);
    if (!batch->blocked)
      return error;
    await_locked(batch->blocked);
    batch->blocked = NULL;
  }
}

static bool touches_shared_locked(uintptr_t begin, uintptr_t end) {
  for (struct allocation *a = allocations; a; a = a->next) {
    uintptr_t base = (uintptr_t)a->base;
    if (base < end && (begin < base || begin - base < a->bytes))
      return true;
  }
  return false;
}

// Validate the whole span before the first operation. A sync of several
// copies flushes each once.
static int shared_range(uintptr_t begin, size_t length, int prot) {
  STRONG_LOCK(mappings_lock);
  // Keep accepting permission hints on plain linear memory.
  if (prot && !touches_shared_locked(begin, begin + length)) {
    STRONG_UNLOCK(mappings_lock);
    return 0;
  }
  struct batch batch = {0};
  int error = claim_range_locked(begin, length, &batch);
  if (!batch.first) {
    STRONG_UNLOCK(mappings_lock);
    return error;
  }
  begin_change_locked();
  STRONG_UNLOCK(mappings_lock);

#ifdef __wasip1__
  for (struct map *m = batch.first; m && !error; m = m->batch_next)
    error = prot ? protect_shared(m, begin, length, prot)
                 : finish_shared(m, __WAFFLE_SYNC, NULL);
#endif
  STRONG_LOCK(mappings_lock);
  release_batch_locked(&batch);
  end_change_locked();
  STRONG_UNLOCK(mappings_lock);
  return error;
}

static void zero_private_anon_locked(uintptr_t begin, size_t length) {
  size_t remaining = length;
  uintptr_t cur = begin;
  while (remaining > 0) {
    struct map *m = find_map_at_locked(cur);
    if (!m)
      return;
    size_t avail = available(m, cur);
    size_t step = avail < remaining ? avail : remaining;
    if ((m->flags & MAP_ANON) && (m->flags & MAP_TYPE) == MAP_PRIVATE)
      memset((void *)cur, 0, step);
    cur += step;
    remaining -= step;
  }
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
  if (begin & (PAGESIZE - 1))
    return status(EINVAL);
  if (!prot || (prot & ~(PROT_READ | PROT_WRITE)))
    return status(ENOTSUP);
  if (!length)
    return 0;
  size_t rounded;
  int error = validate_aligned_span(addr, length, &rounded);
  if (error)
    return status(error);
  uint64_t memory_size = (uint64_t)__builtin_wasm_memory_size(0) * PAGESIZE;
  if (begin + rounded > memory_size)
    return status(ENOMEM);
  return status(shared_range(begin, rounded, prot));
}

int msync(void *addr, size_t length, int flags) {
  __waffle_cancel_test_entry();
  const int valid_flags = MS_ASYNC | MS_SYNC | MS_INVALIDATE;
  if ((flags & ~valid_flags) || ((flags & MS_ASYNC) && (flags & MS_SYNC)) ||
      ((uintptr_t)addr & (PAGESIZE - 1)))
    return status(EINVAL);
  if (!length)
    return 0;
  size_t rounded;
  int error = validate_aligned_span(addr, length, &rounded);
  if (error)
    return status(error);
  return status(shared_range((uintptr_t)addr, rounded, PROT_NONE));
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
  error = check_mapped_range_locked(begin, rounded_len, NULL, advice);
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
  int error = check_mapped_range_locked(begin, length, NULL, MADV_NORMAL);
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
