// Exercise the installed profile, including its import signature, against
// scripted replies. Each expectation describes a single libc operation.
#define _GNU_SOURCE
#define _WASI_EMULATED_MMAN
#include <assert.h>
#include <errno.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>
#include <wasi/waffle_posix.h>

enum { PAGE = 65536, RW = PROT_READ | PROT_WRITE, FILE_FD = 42, ANON_FD = 53 };
#define FAILS(call, result, error)                                             \
  do {                                                                         \
    errno = 0;                                                                 \
    assert((call) == (result) && errno == (error));                            \
  } while (0)

struct cover {
  size_t bytes;
  char *base;
  void *shadow;
};

enum phase { DONE, QUERY, COMMIT, ONCE };
static struct {
  enum phase phase;
  uint32_t op;
  int fd;
  off_t offset;
  size_t length;
  int prot;
  void *old;
  void *other_sync;
  size_t old_length;
  struct cover *target;
  size_t bias;
  struct cover *release;
  int query_error, error;
  // The answer to the query after a retry.
  int later_error;
  int retry, lost_race, query_only, claimed;
  // An anonymous mmap asks a first question, before it has a file.
  int fileless;
  // A refused commit with the reason gone or still there at the next query.
  struct cover *replacement;
  int refuse;
  // The munmap finishes one more request, of this length.
  size_t then_length;
  int then_error;
  char prefix;
} call;

static void expect(uint32_t op, void *old, size_t old_length, size_t length,
                   int prot, struct cover *target) {
  assert(call.phase == DONE);
  memset(&call, 0, sizeof(call));
  call.phase = op == __WAFFLE_UNMAP || op == __WAFFLE_SYNC ? ONCE : QUERY;
  call.op = op;
  call.fd = op == __WAFFLE_MAP ? FILE_FD : -1;
  call.old = old;
  call.old_length = old_length;
  call.length = length;
  call.prot = prot;
  call.target = target;
}

static void expect_map(size_t length, int prot, struct cover *target) {
  expect(__WAFFLE_MAP, NULL, 0, length, prot, target);
}

static void expect_drop(void *old, size_t length, struct cover *release) {
  expect(__WAFFLE_UNMAP, old, length, 0, 0, NULL);
  call.release = release;
}

// Catch early frees, wrong capacities, leaked proposals and double ownership.
enum { SLOTS = 8 };
struct block {
  void *ptr;
  size_t size;
  int held;
};
static struct block blocks[SLOTS];
static int active, fail_after;
// Only the adjacent-range test uses these two deterministic allocator slots.
static _Alignas(PAGE) char pair[2 * PAGE];
static int adjacent;
static struct block *block(void *ptr) {
  for (int i = 0; i < SLOTS; i++)
    if (blocks[i].ptr == ptr)
      return blocks + i;
  return NULL;
}

int __real_posix_memalign(void **, size_t, size_t);
int __wrap_posix_memalign(void **ptr, size_t alignment, size_t bytes) {
  if (fail_after && !--fail_after) {
    assert(call.phase == COMMIT);
    call.phase = DONE;
    return ENOMEM;
  }
  if (adjacent) {
    assert(alignment == PAGE && bytes == PAGE && active < 2);
    *ptr = pair + active * PAGE;
  } else {
    int error = __real_posix_memalign(ptr, alignment, bytes);
    if (error)
      return error;
  }
  assert(active < SLOTS && !block(*ptr));
  *block(NULL) = (struct block){.ptr = *ptr, .size = bytes};
  active++;
  return 0;
}

void __real_free(void *);
void __wrap_free(void *ptr) {
  struct block *b = ptr ? block(ptr) : NULL;
  if (b) {
    assert(!b->held);
    b->ptr = NULL;
    active--;
  }
  if (ptr != pair && ptr != pair + PAGE)
    __real_free(ptr);
}

static void check_extent(void *ptr, size_t capacity) {
  assert(ptr && !((uintptr_t)ptr % PAGE));
  assert(block(ptr) && block(ptr)->size == capacity);
}

static void release(__waffle_mapping_t *out) {
  struct cover *a = call.release;
  if (!a)
    return;
  assert(block(a->base)->held);
  block(a->base)->held = 0;
  if (a->shadow)
    block(a->shadow)->held = 0;
  out->released = 1;
  a->base = a->shadow = NULL;
}

// A copy that the caller hasn't claimed can go before the answer arrives. So
// the first answer that names one is followed by a second query.
static int answers_again(const __waffle_mapping_t *out) {
  uintptr_t old = (uintptr_t)call.old, base = (uintptr_t)out->base;
  if (!base || call.claimed || (old >= base && old - base < out->bytes))
    return 0;
  return call.claimed = 1;
}

static int query(__waffle_mapping_t *out) {
  call.phase = DONE;
  if (call.query_error)
    return call.query_error;
  assert(call.target);
  out->bytes = call.target->bytes;
  out->bias = call.bias;
  if (!call.lost_race) {
    out->base = call.target->base;
    out->shadow = call.target->shadow;
  }
  if (call.refuse > 1)
    return 0;
  if (!call.query_only)
    call.phase = answers_again(out) ? QUERY : COMMIT;
  return 0;
}

static int commit(void *copy, void *twin, size_t capacity,
                  __waffle_mapping_t *out) {
  struct cover *a = call.target;
  assert(capacity == a->bytes && copy != twin);
  check_extent(copy, capacity);
  if (twin)
    check_extent(twin, capacity);
  if (call.lost_race) {
    assert(a->base && a->shadow && copy != a->base && twin != a->shadow);
  } else {
    assert(!a->base || copy == a->base);
    assert(!a->shadow || twin == a->shadow);
    assert((twin != NULL) == (a->shadow != NULL || (call.prot & PROT_WRITE)));
  }
  if (call.retry) {
    call.retry = 0;
    call.query_error = call.later_error;
    call.phase = QUERY;
    return EAGAIN;
  }
  if (call.replacement || call.refuse) {
    assert(a->base);
    if (call.replacement)
      call.target = call.replacement;
    call.replacement = NULL;
    call.claimed = 0;
    call.refuse += call.refuse;
    call.phase = QUERY;
    return EINVAL;
  }
  call.phase = DONE;
  if (call.error)
    return call.error;
  if (!a->base) {
    a->base = copy;
    memset(copy, 0, capacity);
    a->base[call.bias] = call.old ? *(char *)call.old : call.prefix;
  }
  if (!a->shadow && twin)
    a->shadow = twin;
  block(a->base)->held = 1;
  if (a->shadow)
    block(a->shadow)->held = 1;
  out->bytes = capacity;
  out->bias = call.bias;
  out->base = a->base;
  out->shadow = a->shadow;
  release(out);
  return 0;
}

static int create_error, truncate_error, anonymous_open, closes;

// A host that shares memory finds no file there. Without a target the caller
// goes no further.
static int refuse_fileless(int fd, off_t offset, size_t length, int prot,
                           size_t capacity) {
  assert(fd == -1 && !offset && !capacity && !anonymous_open);
  assert(length == call.length && prot == call.prot);
  call.fileless = 0;
  if (!call.target)
    call.phase = DONE;
  return EBADF;
}

uint32_t __wrap___waffle_runtime_fs_mmap_shared(uint32_t op, int fd,
                                                int64_t offset, uint32_t length,
                                                uint32_t prot, void *old,
                                                uint32_t old_length, void *copy,
                                                void *twin, uint32_t capacity,
                                                __waffle_mapping_t *out) {
  assert(call.phase != DONE && op == call.op);
  if (call.fileless)
    return refuse_fileless(fd, offset, length, prot, capacity);
  assert(fd == call.fd);
  assert(offset == call.offset && old_length == call.old_length);
  if (call.other_sync && old == call.other_sync) {
    call.other_sync = call.old;
    call.old = old;
  }
  assert(old == call.old);
  assert(length == call.length && prot == call.prot && out);
  *out = (__waffle_mapping_t){0};
  if (call.phase == COMMIT)
    return commit(copy, twin, capacity, out);
  assert(!capacity && !copy && !twin);
  if (call.phase == QUERY)
    return query(out);
  if (call.other_sync) {
    assert(op == __WAFFLE_SYNC);
    call.old = call.other_sync;
    call.other_sync = NULL;
    return 0;
  }
  if (!call.error && call.then_length) {
    call.old_length = call.then_length;
    call.error = call.then_error;
    call.then_length = 0;
    return 0;
  }
  call.phase = DONE;
  if (!call.error)
    release(out);
  return call.error;
}

uint32_t anonymous_file(uint32_t flags, uint32_t *fd) {
  assert(!anonymous_open && flags == MFD_CLOEXEC);
  if (create_error)
    return create_error;
  anonymous_open = 1;
  *fd = ANON_FD;
  return 0;
}

int __wrap_ftruncate(int fd, off_t length) {
  assert(anonymous_open && fd == ANON_FD && length == 2 * PAGE);
  if (!truncate_error)
    return 0;
  errno = truncate_error;
  return -1;
}

int __wrap___close_nocancel(int fd) {
  assert(anonymous_open && fd == ANON_FD);
  anonymous_open = 0;
  closes++;
  // The caller has to report the original error on failed creation.
  errno = EIO;
  return -1;
}

static int closed;
int __wrap_close(int fd) {
  assert(fd == FILE_FD && !closed);
  closed = 1;
  return 0;
}

static void expect_anonymous(struct cover *target) {
  expect_map(2 * PAGE, RW, target);
  call.fd = ANON_FD;
  call.fileless = 1;
}

static void anonymous(void) {
  const int flags = MAP_SHARED | MAP_ANONYMOUS;
  create_error = EMFILE;
  expect_anonymous(NULL);
  FAILS(mmap(NULL, PAGE + 1, RW, flags, -1, 0), MAP_FAILED, EMFILE);
  assert(!closes);
  create_error = 0;
  truncate_error = EFBIG;
  expect_anonymous(NULL);
  FAILS(mmap(NULL, PAGE + 1, RW, flags, -1, 0), MAP_FAILED, EFBIG);
  assert(closes == 1 && !anonymous_open);
  truncate_error = 0;
  struct cover a = {.bytes = 2 * PAGE};
  expect_anonymous(&a);
  call.error = ENOSPC;
  FAILS(mmap(NULL, PAGE + 1, RW, flags, -1, 0), MAP_FAILED, ENOSPC);
  assert(closes == 2 && !anonymous_open && !active);
  expect_anonymous(&a);
  char *p = mmap(NULL, PAGE + 1, RW, flags, -1, 0);
  assert(p == a.base && active == 2 && closes == 3 && !anonymous_open);
  for (size_t i = 0; i < a.bytes; i++)
    assert(!p[i]);
  p[0] = 77;
  expect(__WAFFLE_SYNC, p, a.bytes, 0, 0, NULL);
  assert(!msync(p, a.bytes, MS_SYNC));
  assert(!madvise(p, PAGE, MADV_DONTNEED) && p[0] == 77);
  expect_drop(p, a.bytes, &a);
  assert(!munmap(p, PAGE + 1) && !active);
}

extern int read_error;
static void expect_not_shared(size_t length, int prot, int error) {
  expect_map(length, prot, NULL);
  call.query_error = error;
}

// The host shares no memory with this program, or doesn't have the call. It
// hears of nothing more.
static void copied_file(int error) {
  expect_not_shared(PAGE, PROT_READ, error);
  char *p = mmap(NULL, 4, PROT_READ, MAP_SHARED, FILE_FD, 0);
  assert(p != MAP_FAILED && active == 1 && !memcmp(p, "abcd", 5));
  for (size_t i = 4; i < PAGE; i++)
    assert(!p[i]);
  assert(!msync(p, 4, MS_SYNC) && !msync(p, PAGE, MS_ASYNC) && !msync(p, 1, 0));
  FAILS(msync(p, 1, MS_INVALIDATE), -1, ENOTSUP);
  FAILS(msync(p, PAGE, MS_SYNC | MS_INVALIDATE), -1, ENOTSUP);
  FAILS(madvise(p, PAGE, MADV_DONTNEED), -1, ENOTSUP);
  FAILS(mremap(p, 4, PAGE + 1, MREMAP_MAYMOVE), MAP_FAILED, ENOTSUP);
  assert(mremap(p, PAGE, 4, 0) == p && !memcmp(p, "abcd", 4));
  assert(!munmap(p, 4) && !active);
}

static void copy_stays_readable(void) {
  expect_not_shared(PAGE, PROT_READ, ENOTSUP);
  char *p = mmap(NULL, 4, PROT_READ, MAP_SHARED, FILE_FD, 0);
  assert(p != MAP_FAILED && !mprotect(p, PAGE, PROT_READ));
  FAILS(mprotect(p, 1, RW), -1, ENOTSUP);
  FAILS(mprotect(p, PAGE, PROT_WRITE), -1, ENOTSUP);
  assert(!munmap(p, 4) && !active);
}

// A range that only ends in a copy, or only begins in one, needs its file too.
static void copy_beside_shared(int copy_first) {
  struct cover a = {.bytes = PAGE};
  char *shared = pair + (copy_first ? PAGE : 0);
  adjacent = 1;
  for (int copy = copy_first; active < 2; copy = !copy) {
    if (copy)
      expect_not_shared(PAGE, PROT_READ, ENOTSUP);
    else
      expect_map(PAGE, PROT_READ, &a);
    assert(mmap(NULL, 4, PROT_READ, MAP_SHARED, FILE_FD, 0) != MAP_FAILED);
  }
  adjacent = 0;
  assert(a.base == shared);
  FAILS(mprotect(pair, 2 * PAGE, RW), -1, ENOTSUP);
  FAILS(msync(pair, 2 * PAGE, MS_SYNC | MS_INVALIDATE), -1, ENOTSUP);
  expect(__WAFFLE_SYNC, shared, PAGE, 0, 0, NULL);
  assert(!msync(pair, 2 * PAGE, MS_SYNC));
  expect(__WAFFLE_SYNC, shared, PAGE, 0, 0, NULL);
  assert(!msync(shared, PAGE, MS_SYNC | MS_INVALIDATE));
  expect_drop(shared, PAGE, &a);
  assert(!munmap(shared, PAGE));
  assert(!munmap(pair + (copy_first ? 0 : PAGE), PAGE) && !active);
}

static void writer_needs_sharing(int error) {
  const int writes[] = {RW, PROT_WRITE};
  for (size_t i = 0; i < 2; i++) {
    expect_not_shared(PAGE, writes[i], error);
    FAILS(mmap(NULL, 4, writes[i], MAP_SHARED, FILE_FD, 0), MAP_FAILED, error);
  }
  assert(!active);
}

static void unreadable(void) {
  const int errors[][2] = {{ESPIPE, ENODEV}, {EISDIR, ENODEV}, {EIO, EIO}};
  for (size_t i = 0; i < sizeof(errors) / sizeof(*errors); i++) {
    read_error = errors[i][0];
    expect_not_shared(PAGE, PROT_READ, ENOTSUP);
    FAILS(mmap(NULL, 4, PROT_READ, MAP_SHARED, FILE_FD, 0), MAP_FAILED,
          errors[i][1]);
  }
  read_error = 0;
  assert(!active);
}

// Only the first answer can say that this program shares nothing.
static void other_refusals(void) {
  const int errors[] = {ENODEV, EACCES, EBADF, ENOMEM, EINVAL};
  for (size_t i = 0; i < sizeof(errors) / sizeof(*errors); i++) {
    expect_map(PAGE, PROT_READ, NULL);
    call.query_error = errors[i];
    FAILS(mmap(NULL, 4, PROT_READ, MAP_SHARED, FILE_FD, 0), MAP_FAILED,
          errors[i]);
  }
  assert(!active);
}

static void late_refusal(int error) {
  struct cover a = {.bytes = PAGE};
  expect_map(PAGE, PROT_READ, &a);
  call.retry = 1;
  call.later_error = error;
  FAILS(mmap(NULL, 4, PROT_READ, MAP_SHARED, FILE_FD, 0), MAP_FAILED, error);
  expect_map(PAGE, PROT_READ, &a);
  call.error = error;
  FAILS(mmap(NULL, 4, PROT_READ, MAP_SHARED, FILE_FD, 0), MAP_FAILED, error);
  a.bytes = 2 * PAGE;
  expect_anonymous(&a);
  call.query_error = error;
  FAILS(mmap(NULL, PAGE + 1, RW, MAP_SHARED | MAP_ANONYMOUS, -1, 0), MAP_FAILED,
        error);
  assert(!active && !anonymous_open);
}

// Memory of its own takes no descriptor and no file, not even for a moment.
static void own_anonymous(int error) {
  int before = closes;
  create_error = EMFILE;
  expect_not_shared(2 * PAGE, RW, error);
  call.fd = -1;
  char *p = mmap(NULL, PAGE + 1, RW, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
  create_error = 0;
  assert(p != MAP_FAILED && active == 1);
  assert(closes == before && !anonymous_open);
  for (size_t i = 0; i < 2 * PAGE; i++)
    assert(!p[i]);
  p[PAGE] = 77;
  assert(!mprotect(p, 2 * PAGE, RW));
  assert(!msync(p, 2 * PAGE, MS_SYNC | MS_INVALIDATE));
  assert(!madvise(p, 2 * PAGE, MADV_DONTNEED) && p[PAGE] == 77);
  p = mremap(p, 2 * PAGE, 3 * PAGE, MREMAP_MAYMOVE);
  assert(p != MAP_FAILED && p[PAGE] == 77 && !p[2 * PAGE] && active == 1);
  assert(!munmap(p, 3 * PAGE) && !active);
}

static void holes(void) {
  struct cover a = {.bytes = 5 * PAGE};
  expect_map(3 * PAGE, PROT_READ, &a);
  call.offset = (1LL << 33) + PAGE;
  call.bias = PAGE;
  char *p = mmap(NULL, 3 * PAGE, PROT_READ, MAP_SHARED, FILE_FD, call.offset);
  assert(p == a.base + PAGE && !a.shadow && active == 1);
  a.base[PAGE] = 'x';
  assert(p[0] == 'x');
  FAILS(madvise(p, 1, MADV_DONTNEED), -1, ENOTSUP);
  assert(!posix_madvise(p + 1, PAGE, POSIX_MADV_WILLNEED));
  assert(!munmap(p + PAGE, 1));
  FAILS(munmap(p + PAGE, PAGE), -1, EINVAL);
  FAILS(msync(p, 3 * PAGE, MS_SYNC), -1, ENOMEM);
  FAILS(madvise(p + PAGE, 1, MADV_NORMAL), -1, ENOMEM);
  assert(posix_madvise(p + PAGE - 1, 2, POSIX_MADV_NORMAL) == ENOMEM);
  FAILS(mprotect(p + PAGE, 1, RW), -1, ENOMEM);
  FAILS(mremap(p, 3 * PAGE, PAGE, MREMAP_MAYMOVE), MAP_FAILED, EFAULT);
  expect(__WAFFLE_SYNC, p, 3 * PAGE, 0, 0, NULL);
  call.error = EIO;
  FAILS(msync(p, 1, MS_SYNC), -1, EIO);
  expect(__WAFFLE_SYNC, p, 3 * PAGE, 0, 0, NULL);
  assert(!msync(p + 2 * PAGE, PAGE, MS_ASYNC | MS_INVALIDATE));
  assert(!munmap(p, 1));
  expect_drop(p, 3 * PAGE, NULL);
  call.error = EBUSY;
  FAILS(munmap(p + 2 * PAGE, 1), -1, EBUSY);
  assert(active == 1 && !madvise(p + 2 * PAGE, 1, MADV_NORMAL));
  expect_drop(p, 3 * PAGE, &a);
  assert(!munmap(p + 2 * PAGE, 1) && !active);
}

static void sync_neighbors(void) {
  struct cover first = {.bytes = PAGE}, second = {.bytes = PAGE};
  adjacent = 1;
  expect_map(PAGE, PROT_READ, &first);
  assert(mmap(NULL, PAGE, PROT_READ, MAP_SHARED, FILE_FD, 0) == pair);
  expect_map(PAGE, PROT_READ, &second);
  call.offset = PAGE;
  assert(mmap(NULL, PAGE, PROT_READ, MAP_SHARED, FILE_FD, PAGE) == pair + PAGE);
  adjacent = 0;
  expect(__WAFFLE_SYNC, pair, PAGE, 0, 0, NULL);
  call.other_sync = pair + PAGE;
  assert(!msync(pair, 2 * PAGE, MS_SYNC));
  expect_drop(pair, PAGE, &first);
  assert(!munmap(pair, PAGE));
  expect_drop(pair + PAGE, PAGE, &second);
  assert(!munmap(pair + PAGE, PAGE) && !active);
}

static void failures(void) {
  struct cover a = {.bytes = PAGE};
  expect_map(PAGE, PROT_READ, NULL);
  call.query_error = EACCES;
  FAILS(mmap(NULL, 1, PROT_READ, MAP_SHARED, FILE_FD, 0), MAP_FAILED, EACCES);
  expect_map(PAGE, RW, &a);
  fail_after = 2;
  FAILS(mmap(NULL, 1, RW, MAP_SHARED, FILE_FD, 0), MAP_FAILED, ENOMEM);
  assert(!active);
  expect_map(PAGE, PROT_READ, &a);
  char *p = mmap(NULL, 1, PROT_READ, MAP_SHARED, FILE_FD, 0);
  assert(p == a.base && active == 1);
  expect(__WAFFLE_PROTECT, p, PAGE, PAGE, RW, &a);
  call.query_error = EACCES;
  FAILS(mprotect(p, 1, RW), -1, EACCES);
  expect(__WAFFLE_PROTECT, p, PAGE, PAGE, RW, &a);
  call.error = ENOSPC;
  FAILS(mprotect(p, 1, RW), -1, ENOSPC);
  assert(!a.shadow && active == 1);
  expect_drop(p, PAGE, &a);
  assert(!munmap(p, 1) && !active);
}

static void aliases(void) {
  struct cover a = {.bytes = 4 * PAGE};
  expect_map(3 * PAGE, PROT_READ, &a);
  char *all = mmap(NULL, 3 * PAGE, PROT_READ, MAP_SHARED, FILE_FD, 0);
  assert(all == a.base && active == 1);
  expect_map(PAGE, RW, &a);
  call.bias = call.offset = PAGE;
  call.retry = 1;
  char *middle = mmap(NULL, PAGE, RW, MAP_SHARED, FILE_FD, PAGE);
  assert(middle == all + PAGE && a.shadow && active == 2);
  expect_map(PAGE, RW, &a);
  call.lost_race = 1;
  call.bias = call.offset = PAGE;
  assert(mmap(NULL, 1, RW, MAP_SHARED, FILE_FD, PAGE) == middle && active == 2);
  expect(__WAFFLE_SYNC, middle, PAGE, 0, 0, NULL);
  assert(!msync(middle, 2 * PAGE, MS_SYNC | MS_INVALIDATE));
  expect_drop(middle, PAGE, NULL);
  assert(!munmap(middle, PAGE) && active == 2);
  expect_drop(middle, PAGE, NULL);
  assert(!munmap(middle, 1) && active == 2);
  // The original reader now owns the twin added through its alias.
  expect(__WAFFLE_REMAP, all, 3 * PAGE, a.bytes, RW, &a);
  assert(mremap(all, 3 * PAGE, a.bytes, 0) == all);
  expect_drop(all, a.bytes, &a);
  assert(!munmap(all, a.bytes) && !active);
}

// Resize one of two references onto an already live, larger cover. The
// source still serves the other request, and both destinations share a twin.
static void growth(void) {
  struct cover small = {.bytes = PAGE}, large = {.bytes = 2 * PAGE};
  expect_map(PAGE, RW, &small);
  char *a = mmap(NULL, PAGE, RW, MAP_SHARED, FILE_FD, 0);
  assert(a == small.base);
  expect_map(PAGE, RW, &small);
  assert(mmap(NULL, PAGE, RW, MAP_SHARED, FILE_FD, 0) == a);
  a[0] = 'x';
  expect_map(large.bytes, RW, &large);
  call.prefix = a[0];
  char *b = mmap(NULL, large.bytes, RW, MAP_SHARED, FILE_FD, 0);
  assert(b == large.base && b != a && b[0] == 'x' && !b[PAGE]);
  expect(__WAFFLE_REMAP, a, PAGE, large.bytes, RW, &large);
  assert(mremap(a, 1, PAGE + 1, MREMAP_MAYMOVE) == b && active == 4);
  expect_drop(a, PAGE, &small);
  assert(!munmap(a, 1) && active == 2);
  expect_drop(b, large.bytes, NULL);
  assert(!munmap(b, large.bytes) && active == 2 && b[0] == 'x');
  b[0] = 'z';
  char saved = b[0];
  expect_drop(b, large.bytes, &large);
  assert(!munmap(b, large.bytes) && !active);

  // A cursor pool can also drop its only view before growing again.
  struct cover larger = {.bytes = 3 * PAGE};
  expect_map(larger.bytes, RW, &larger);
  call.prefix = saved;
  b = mmap(NULL, larger.bytes, RW, MAP_SHARED, FILE_FD, 0);
  assert(b == larger.base && b[0] == 'z' && !b[2 * PAGE]);
  assert(!munmap(b + PAGE, PAGE));
  expect_drop(b, larger.bytes, &larger);
  assert(!munmap(b, larger.bytes) && !active);
}

static void after_close(void) {
  struct cover a = {.bytes = 3 * PAGE}, grown = {.bytes = 5 * PAGE};
  expect_map(PAGE, PROT_READ, &a);
  call.bias = call.offset = PAGE;
  char *p = mmap(NULL, PAGE, PROT_READ, MAP_SHARED, FILE_FD, PAGE);
  assert(p == a.base + PAGE && !a.shadow);
  assert(!close(FILE_FD) && closed);
  expect(__WAFFLE_PROTECT, p, PAGE, PAGE, RW, &a);
  call.bias = PAGE;
  assert(!mprotect(p, 1, RW) && active == 2);
  void *shadow = a.shadow;
  p[0] = 'x';
  expect(__WAFFLE_PROTECT, p, PAGE, PAGE, PROT_READ, &a);
  call.bias = PAGE;
  assert(!mprotect(p, PAGE, PROT_READ) && a.shadow == shadow);
  expect(__WAFFLE_REMAP, p, PAGE, 2 * PAGE, PROT_READ, &a);
  call.bias = PAGE;
  assert(mremap(p, 1, PAGE + 1, 0) == p);
  expect(__WAFFLE_PROTECT, p, 2 * PAGE, 2 * PAGE, RW, &a);
  call.bias = PAGE;
  assert(!mprotect(p + PAGE, PAGE, RW) && a.shadow == shadow);
  assert(active == 2);
  expect(__WAFFLE_REMAP, p, 2 * PAGE, 4 * PAGE, RW, &grown);
  call.query_only = 1;
  FAILS(mremap(p, 2 * PAGE, 4 * PAGE, 0), MAP_FAILED, ENOMEM);
  expect(__WAFFLE_REMAP, p, 2 * PAGE, 4 * PAGE, RW, &grown);
  call.error = ENOSPC;
  FAILS(mremap(p, 2 * PAGE, 4 * PAGE, MREMAP_MAYMOVE), MAP_FAILED, ENOSPC);
  assert(active == 2 && p[0] == 'x');
  expect(__WAFFLE_REMAP, p, 2 * PAGE, 4 * PAGE, RW, &grown);
  call.bias = PAGE;
  call.retry = 1;
  call.release = &a;
  p = mremap(p, 2 * PAGE, 4 * PAGE, MREMAP_MAYMOVE);
  assert(p == grown.base + PAGE && p[0] == 'x' && !p[PAGE] && active == 2);
  expect_drop(p, 4 * PAGE, &grown);
  assert(!munmap(p, 4 * PAGE) && !active);
}

static void expect_protect(void *old, size_t length, int prot,
                           struct cover *target) {
  expect(__WAFFLE_PROTECT, old, length, length, prot, target);
}

// The host protects a whole copy, and one for reading no longer publishes its
// bytes. Any call that expect() did not announce stops the test.
static void partial_downgrade(void) {
  struct cover a = {.bytes = 2 * PAGE};
  expect_map(a.bytes, RW, &a);
  char *p = mmap(NULL, a.bytes, RW, MAP_SHARED, FILE_FD, 0);
  assert(p == a.base);
  assert(!mprotect(p + PAGE, PAGE, PROT_READ));
  assert(!mprotect(p + PAGE, PAGE, PROT_READ));
  assert(!mprotect(p, a.bytes, RW));
  assert(!mprotect(p + PAGE, PAGE, PROT_READ));
  // A refused downgrade leaves the first page writable.
  expect_protect(p, a.bytes, PROT_READ, &a);
  call.error = EIO;
  FAILS(mprotect(p, PAGE, PROT_READ), -1, EIO);
  assert(!mprotect(p + PAGE, PAGE, PROT_READ));
  expect_protect(p, a.bytes, PROT_READ, &a);
  assert(!mprotect(p, PAGE, PROT_READ));
  assert(!mprotect(p, a.bytes, PROT_READ));

  // One page for writing upgrades the copy, and its unmap leaves no writer.
  expect_protect(p, a.bytes, RW, &a);
  assert(!mprotect(p, PAGE, RW));
  assert(!mprotect(p + PAGE, PAGE, PROT_READ));
  assert(!munmap(p, PAGE));
  expect_protect(p, a.bytes, PROT_READ, &a);
  assert(!mprotect(p + PAGE, PAGE, PROT_READ));
  expect_drop(p, a.bytes, &a);
  assert(!munmap(p + PAGE, PAGE) && !active);
}

// Two components map the same range, and only one of them writes. Nothing in
// their later calls tells which of the two is asking.
static void alias_downgrade(int writer_first) {
  struct cover a = {.bytes = 2 * PAGE};
  int first = writer_first ? RW : PROT_READ;
  int second = writer_first ? PROT_READ : RW;
  expect_map(a.bytes, first, &a);
  char *p = mmap(NULL, a.bytes, first, MAP_SHARED, FILE_FD, 0);
  expect_map(a.bytes, second, &a);
  assert(mmap(NULL, a.bytes, second, MAP_SHARED, FILE_FD, 0) == p);
  assert(!mprotect(p, a.bytes, PROT_READ));
  // A third request for one page neither hides nor ends the writer's.
  expect_map(PAGE, PROT_READ, &a);
  call.bias = call.offset = PAGE;
  assert(mmap(NULL, PAGE, PROT_READ, MAP_SHARED, FILE_FD, PAGE) == p + PAGE);
  assert(!mprotect(p + PAGE, PAGE, PROT_READ));
  expect_drop(p + PAGE, PAGE, NULL);
  assert(!munmap(p + PAGE, PAGE));
  expect_drop(p, a.bytes, NULL);
  assert(!munmap(p, a.bytes));
  // Whoever is left may be the writer. Its own downgrade is the last one.
  assert(!mprotect(p, PAGE, PROT_READ));
  expect_protect(p, a.bytes, PROT_READ, &a);
  assert(!mprotect(p + PAGE, PAGE, PROT_READ));
  expect_drop(p, a.bytes, &a);
  assert(!munmap(p, a.bytes) && !active);
}

// The host finds a request by the last part of its first length, so every
// later call has to name that length.
static void shrink(void) {
  struct cover small = {.bytes = PAGE}, two = {.bytes = 2 * PAGE};
  struct cover three = {.bytes = 3 * PAGE};
  expect_map(PAGE, RW, &small);
  char *p = mmap(NULL, PAGE, RW, MAP_SHARED, FILE_FD, 0);
  p[0] = 'x';
  expect(__WAFFLE_REMAP, p, PAGE, two.bytes, RW, &two);
  call.release = &small;
  p = mremap(p, PAGE, two.bytes, MREMAP_MAYMOVE);
  assert(p == two.base && p[0] == 'x' && active == 2);

  assert(mremap(p, two.bytes, 1, 0) == p);
  FAILS(msync(p, two.bytes, MS_SYNC), -1, ENOMEM);
  FAILS(munmap(p + PAGE, PAGE), -1, EINVAL);
  FAILS(mremap(p, two.bytes, PAGE, 0), MAP_FAILED, EFAULT);
  assert(mremap(p, PAGE, PAGE, 0) == p);
  expect(__WAFFLE_SYNC, p, two.bytes, 0, 0, NULL);
  assert(!msync(p, PAGE, MS_SYNC));
  assert(mremap(p, PAGE, two.bytes, 0) == p);
  assert(!madvise(p, two.bytes, MADV_NORMAL));

  // The page that goes was the last one for writing.
  assert(!mprotect(p, PAGE, PROT_READ));
  assert(mremap(p, two.bytes, PAGE, MREMAP_MAYMOVE) == p);
  expect_protect(p, two.bytes, PROT_READ, &two);
  assert(!mprotect(p, PAGE, PROT_READ));
  assert(mremap(p, PAGE, two.bytes, 0) == p);
  expect_protect(p, two.bytes, RW, &two);
  assert(!mprotect(p + PAGE, PAGE, RW));
  assert(mremap(p, two.bytes, PAGE, 0) == p);

  expect(__WAFFLE_REMAP, p, two.bytes, three.bytes, RW, &three);
  call.query_only = 1;
  FAILS(mremap(p, PAGE, three.bytes, 0), MAP_FAILED, ENOMEM);
  expect(__WAFFLE_REMAP, p, two.bytes, three.bytes, RW, &three);
  call.release = &two;
  p = mremap(p, PAGE, three.bytes, MREMAP_MAYMOVE);
  assert(p == three.base && p[0] == 'x' && active == 2);
  assert(mremap(p, three.bytes, 2 * PAGE, 0) == p);
  assert(!munmap(p, PAGE));
  expect_drop(p, three.bytes, &three);
  assert(!munmap(p + PAGE, PAGE) && !active);
}

// Two components unmap their own requests in pieces. Each call takes one
// reference off each of its pages, so nothing is left after the last one.
static void unmap_in_pieces(void) {
  struct cover a = {.bytes = 3 * PAGE};
  expect_map(a.bytes, RW, &a);
  char *p = mmap(NULL, a.bytes, RW, MAP_SHARED, FILE_FD, 0);
  expect_map(2 * PAGE, RW, &a);
  assert(mmap(NULL, 2 * PAGE, RW, MAP_SHARED, FILE_FD, 0) == p);
  assert(!munmap(p, PAGE));
  assert(!munmap(p + PAGE, 2 * PAGE));
  FAILS(munmap(p + 2 * PAGE, PAGE), -1, EINVAL);
  // Both requests have one page left. The second release fails, so none goes.
  expect_drop(p, a.bytes, NULL);
  call.then_length = 2 * PAGE;
  call.then_error = EIO;
  FAILS(munmap(p, 2 * PAGE), -1, EIO);
  assert(!madvise(p, 2 * PAGE, MADV_NORMAL) && active == 2);
  expect_drop(p, a.bytes, &a);
  assert(!munmap(p, 2 * PAGE) && !active);
}

// The host has one reference left for two requests. A move would take it along
// and leave the other request without a copy.
static void move_after_failure(void) {
  struct cover a = {.bytes = 2 * PAGE}, larger = {.bytes = 4 * PAGE};
  expect_map(a.bytes, RW, &a);
  char *p = mmap(NULL, a.bytes, RW, MAP_SHARED, FILE_FD, 0);
  assert(!munmap(p, PAGE));
  expect_map(PAGE, RW, &a);
  assert(mmap(NULL, PAGE, RW, MAP_SHARED, FILE_FD, 0) == p);
  expect_drop(p, a.bytes, NULL);
  call.then_length = PAGE;
  call.then_error = EIO;
  FAILS(munmap(p, a.bytes), -1, EIO);

  expect(__WAFFLE_REMAP, p, PAGE, larger.bytes, RW, &larger);
  call.query_only = 1;
  FAILS(mremap(p, PAGE, larger.bytes, MREMAP_MAYMOVE), MAP_FAILED, ENOMEM);
  assert(!munmap(p, PAGE));
  expect_drop(p, a.bytes, &a);
  assert(!munmap(p + PAGE, PAGE) && !active);
}

// Two requests end in one munmap, and the host refuses the second release. The
// repeated call drops just the reference that is left. One release too many
// would be a call that nobody announced.
static void unmap_after_refusal(struct cover *a) {
  char *p = a->base;
  expect_drop(p, a->bytes, NULL);
  call.then_length = PAGE;
  call.then_error = EIO;
  FAILS(munmap(p, a->bytes), -1, EIO);
  assert(!madvise(p, a->bytes, MADV_NORMAL) && p[0] == 'x');
  expect_drop(p, a->bytes, a);
  assert(!munmap(p, a->bytes) && !a->base);
}

// A request that moves takes its reference to the new copy.
static void unmap_after_move(void) {
  struct cover a = {.bytes = 2 * PAGE}, larger = {.bytes = 3 * PAGE};
  expect_map(a.bytes, RW, &a);
  char *p = mmap(NULL, a.bytes, RW, MAP_SHARED, FILE_FD, 0);
  p[0] = 'x';
  assert(!munmap(p, PAGE));
  for (int i = 0; i < 2; i++) {
    expect_map(PAGE, RW, &a);
    assert(mmap(NULL, PAGE, RW, MAP_SHARED, FILE_FD, 0) == p);
  }
  expect(__WAFFLE_REMAP, p, PAGE, larger.bytes, RW, &larger);
  char *q = mremap(p, PAGE, larger.bytes, MREMAP_MAYMOVE);
  assert(q == larger.base && q != p && q[0] == 'x' && active == 4);
  unmap_after_refusal(&a);
  assert(active == 2 && q[0] == 'x');
  expect_drop(q, larger.bytes, &larger);
  assert(!munmap(q, larger.bytes) && !active);
}

// A request that grows where it is keeps the reference it has.
static void unmap_after_growth(void) {
  struct cover a = {.bytes = 3 * PAGE};
  expect_map(2 * PAGE, RW, &a);
  char *p = mmap(NULL, 2 * PAGE, RW, MAP_SHARED, FILE_FD, 0);
  p[0] = 'x';
  expect(__WAFFLE_REMAP, p, 2 * PAGE, a.bytes, RW, &a);
  assert(mremap(p, 2 * PAGE, a.bytes, 0) == p && active == 2);
  assert(!munmap(p, PAGE));
  expect_map(PAGE, RW, &a);
  assert(mmap(NULL, PAGE, RW, MAP_SHARED, FILE_FD, 0) == p);
  unmap_after_refusal(&a);
  assert(!active);
}

static void unmap_equal_requests(void) {
  struct cover a = {.bytes = 3 * PAGE};
  expect_map(a.bytes, RW, &a);
  char *p = mmap(NULL, a.bytes, RW, MAP_SHARED, FILE_FD, 0);
  expect_map(a.bytes, RW, &a);
  assert(mmap(NULL, a.bytes, RW, MAP_SHARED, FILE_FD, 0) == p);
  assert(!munmap(p, PAGE));
  assert(!munmap(p, 2 * PAGE));
  expect_drop(p, a.bytes, NULL);
  assert(!munmap(p + PAGE, 2 * PAGE));
  expect_drop(p, a.bytes, &a);
  assert(!munmap(p + 2 * PAGE, PAGE) && !active);
}

// The descriptor or a seal changes after the last query. The old copy is then
// in the way, and the caller has done nothing wrong.
static void changed_at_commit(int prot) {
  struct cover old = {.bytes = PAGE}, other = {.bytes = PAGE};
  expect_map(PAGE, RW, &old);
  char *p = mmap(NULL, PAGE, RW, MAP_SHARED, FILE_FD, 0);
  expect_map(PAGE, prot, &old);
  call.replacement = &other;
  char *q = mmap(NULL, PAGE, prot, MAP_SHARED, FILE_FD, 0);
  assert(q == other.base && q != p && p == old.base);
  assert(!other.shadow == !(prot & PROT_WRITE));
  // Changed again, to a file that has a copy.
  expect_map(PAGE, prot, &old);
  call.replacement = &other;
  assert(mmap(NULL, PAGE, prot, MAP_SHARED, FILE_FD, 0) == q);
  expect_drop(q, PAGE, NULL);
  assert(!munmap(q, PAGE));
  expect_drop(q, PAGE, &other);
  assert(!munmap(q, PAGE));

  // The same answer again makes the refusal final. Nothing stays claimed.
  expect_map(PAGE, prot, &old);
  call.refuse = 1;
  FAILS(mmap(NULL, PAGE, prot, MAP_SHARED, FILE_FD, 0), MAP_FAILED, EINVAL);
  const int errors[] = {EPERM, EACCES, EBADF, ENOSPC};
  for (size_t i = 0; i < sizeof(errors) / sizeof(*errors); i++) {
    expect_map(PAGE, prot, &old);
    call.error = errors[i];
    FAILS(mmap(NULL, PAGE, prot, MAP_SHARED, FILE_FD, 0), MAP_FAILED,
          errors[i]);
  }
  expect_map(PAGE, prot, &other);
  call.error = EINVAL;
  FAILS(mmap(NULL, PAGE, prot, MAP_SHARED, FILE_FD, 0), MAP_FAILED, EINVAL);
  expect_drop(p, PAGE, &old);
  assert(!munmap(p, PAGE) && !active);
}

void shared_mappings(void) {
  assert(!active);
  failures();
  anonymous();
  copied_file(ENOTSUP);
  copied_file(ENOSYS);
  copy_stays_readable();
  copy_beside_shared(0);
  copy_beside_shared(1);
  writer_needs_sharing(ENOTSUP);
  writer_needs_sharing(ENOSYS);
  unreadable();
  other_refusals();
  late_refusal(ENOTSUP);
  late_refusal(ENOSYS);
  own_anonymous(ENOTSUP);
  own_anonymous(ENOSYS);
  holes();
  sync_neighbors();
  aliases();
  growth();
  after_close();
  partial_downgrade();
  alias_downgrade(0);
  alias_downgrade(1);
  shrink();
  unmap_in_pieces();
  unmap_equal_requests();
  move_after_failure();
  unmap_after_move();
  unmap_after_growth();
  changed_at_commit(RW);
  changed_at_commit(PROT_READ);
  assert(call.phase == DONE && !active);
}
