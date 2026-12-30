// Owners of one copy unmap their own requests in pieces, in every order. A page
// has to go with its last owner and the copy with its last page. A small host
// counts references and can refuse any one of its calls.
#define _GNU_SOURCE
#define _WASI_EMULATED_MMAN
#define __WAFFLE_PROFILE_HOOKS_DEFINED
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <string.h>
#include <sys/mman.h>
#include <wasi/waffle_posix.h>

enum { PAGE = 65536, PAGES = 4, COVER = PAGES * PAGE, FD = 42 };
enum { OWNERS = 3, STEPS = OWNERS * PAGES, NEVER = -1 };
enum { RW = PROT_READ | PROT_WRITE };

static struct {
  char *base;
  void *shadow;
  int references;
  bool writing;
  int unmaps, refused;
} host;

// A copy and its twin. More would be a leak.
static _Alignas(PAGE) char arena[2][COVER];
static bool used[2];
int __wrap_posix_memalign(void **ptr, size_t alignment, size_t bytes) {
  assert(alignment == PAGE && bytes == COVER);
  int slot = used[0];
  assert(!used[slot]);
  used[slot] = true;
  *ptr = arena[slot];
  return 0;
}

void __real_free(void *);
void __wrap_free(void *ptr) {
  if (ptr != arena[0] && ptr != arena[1]) {
    __real_free(ptr);
    return;
  }
  assert(ptr != host.base && ptr != host.shadow);
  int slot = ptr == arena[1];
  assert(used[slot]);
  used[slot] = false;
}

static void adopt(char *copy, void *twin) {
  assert(copy && twin);
  assert(!host.base || (host.base == copy && host.shadow == twin));
  host.base = copy;
  host.shadow = twin;
  host.references++;
  host.writing = true;
}

static int drop(__waffle_mapping_t *out) {
  if (++host.unmaps == host.refused)
    return EIO;
  if (--host.references)
    return 0;
  host.base = host.shadow = NULL;
  host.writing = false;
  out->released = 1;
  return 0;
}

__wasi_errno_t __waffle_mmap_shared_hook(uint32_t op, int fd, int64_t offset,
                                         uint32_t length, uint32_t prot,
                                         void *old, uint32_t old_length,
                                         void *copy, void *twin,
                                         uint32_t capacity,
                                         __waffle_mapping_t *out) {
  *out = (__waffle_mapping_t){
      .bytes = COVER, .base = host.base, .shadow = host.shadow};
  if (op == __WAFFLE_MAP) {
    assert(fd == FD && !old && offset + length <= COVER);
    out->bias = offset;
  } else {
    assert(host.references > 0 && (char *)old >= host.base);
    assert((char *)old + old_length <= host.base + COVER);
  }
  if (op == __WAFFLE_UNMAP)
    return drop(out);
  assert(op == __WAFFLE_MAP || op == __WAFFLE_PROTECT);
  if (!capacity)
    return 0;
  if (op == __WAFFLE_MAP)
    adopt(copy, twin);
  else
    host.writing = prot & PROT_WRITE;
  out->base = host.base;
  out->shadow = host.shadow;
  return 0;
}

struct run {
  int first, pages;
};
static const struct run runs[] = {{0, 1}, {0, 2}, {0, 3}, {0, 4}, {1, 1},
                                  {1, 2}, {1, 3}, {2, 1}, {2, 2}, {3, 1}};
enum { RUNS = sizeof(runs) / sizeof(*runs) };

struct shape {
  struct run requests[OWNERS];
  int orders;
};

// The pages that each owner still has, one bit for each.
typedef unsigned owned[OWNERS];
struct step {
  int owner;
  struct run run;
};

static unsigned bits(struct run run) {
  return ((1u << run.pages) - 1) << run.first;
}

static int owners_of(const owned own, int page) {
  int owners = 0;
  for (int i = 0; i < OWNERS; i++)
    owners += own[i] >> page & 1;
  return owners;
}

static char *map_all(const struct shape *shape, owned own) {
  char *base = NULL;
  for (int i = 0; i < OWNERS; i++) {
    struct run run = shape->requests[i];
    own[i] = bits(run);
    if (!run.pages)
      continue;
    char *p =
        mmap(NULL, run.pages * PAGE, RW, MAP_SHARED, FD, run.first * PAGE);
    assert(p != MAP_FAILED && p == host.base + run.first * PAGE);
    base = host.base;
  }
  return base;
}

static void check_pages(char *base, const owned own) {
  bool any = false;
  for (int i = 0; i < PAGES; i++) {
    bool live = owners_of(own, i);
    int error = posix_madvise(base + i * PAGE, 1, POSIX_MADV_NORMAL);
    assert(error == (live ? 0 : ENOMEM));
    any |= live;
  }
  assert(any == (host.references > 0));
}

// A page with two owners stays writable. So this shows whether libc still
// counts a single owner for each of the others, and none for those that went.
static void downgrade(char *base, const owned own) {
  bool writing = false;
  for (int i = 0; i < PAGES; i++) {
    int owners = owners_of(own, i);
    assert(mprotect(base + i * PAGE, PAGE, PROT_READ) == (owners ? 0 : -1));
    writing |= owners > 1;
  }
  assert(host.writing == writing);
}

static bool unmap(char *base, owned own, struct step step) {
  int refused = host.refused;
  bool refuse = host.unmaps < refused;
  int result = munmap(base + step.run.first * PAGE, step.run.pages * PAGE);
  refuse = refuse && host.unmaps >= refused;
  assert(result == (refuse ? -1 : 0) && (!refuse || errno == EIO));
  if (!refuse)
    own[step.owner] &= ~bits(step.run);
  check_pages(base, own);
  return !refuse;
}

// Refuse one of the host's calls, and repeat the munmap at once or last.
struct trial {
  int refused;
  bool defer;
  int downgrade_at;
};

// Whether the host had a call to refuse.
static bool play(const struct shape *shape, const struct step *steps, int count,
                 struct trial trial) {
  owned own;
  struct step last = {0};
  bool deferred = false;
  host.unmaps = 0;
  host.refused = trial.refused;
  char *base = map_all(shape, own);
  for (int i = 0; i < count; i++) {
    if (i == trial.downgrade_at)
      downgrade(base, own);
    if (unmap(base, own, steps[i]))
      continue;
    deferred = trial.defer;
    last = steps[i];
    assert(deferred || unmap(base, own, last));
  }
  assert(!deferred || unmap(base, own, last));
  assert(!host.references && !host.base && !used[0] && !used[1]);
  return trial.refused && host.unmaps >= trial.refused;
}

static int orders;
static void try_order(const struct shape *shape, const struct step *steps,
                      int count) {
  orders++;
  for (int i = 0; i < count; i++)
    play(shape, steps, count, (struct trial){.downgrade_at = i});
  struct trial trial = {.refused = 1, .downgrade_at = NEVER};
  while (play(shape, steps, count, trial)) {
    trial.defer = !trial.defer;
    trial.refused += !trial.defer;
  }
}

static void explore(const struct shape *shape, const owned own,
                    struct step *steps, int count) {
  if (!own[0] && !own[1] && !own[2]) {
    try_order(shape, steps, count);
    return;
  }
  for (int i = 0; i < OWNERS * RUNS; i++) {
    struct step step = {.owner = i / RUNS, .run = runs[i % RUNS]};
    unsigned pages = bits(step.run);
    if ((own[step.owner] & pages) != pages)
      continue;
    owned rest;
    memcpy(rest, own, sizeof(rest));
    rest[step.owner] &= ~pages;
    steps[count] = step;
    explore(shape, rest, steps, count + 1);
  }
}

int main(void) {
  static const struct shape shapes[] = {
      {{{0, 2}, {0, 2}}, 38},           {{{0, 3}, {0, 2}}, 212},
      {{{0, 3}, {0, 3}}, 1370},         {{{0, 4}, {0, 3}}, 10112},
      {{{0, 3}, {1, 3}}, 1370},         {{{0, 2}, {0, 2}, {0, 2}}, 1158},
      {{{0, 3}, {0, 2}, {1, 2}}, 8742},
  };
  for (size_t i = 0; i < sizeof(shapes) / sizeof(*shapes); i++) {
    owned own;
    for (int k = 0; k < OWNERS; k++)
      own[k] = bits(shapes[i].requests[k]);
    struct step steps[STEPS];
    orders = 0;
    explore(shapes + i, own, steps, 0);
    assert(orders == shapes[i].orders);
  }
  return 0;
}
