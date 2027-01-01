// Run mapping calls against a small host that keeps the kernel's rules for
// claims. A second call on a claimed copy has to wait in libc and then succeed.
// Nothing here measures time. A call that never returns is a hang.
#define _GNU_SOURCE
#define _WAFFLE_CONTINUATION_FORK
#define _WASI_EMULATED_MMAN
#define __WAFFLE_PROFILE_HOOKS_DEFINED
#include <assert.h>
#include <errno.h>
#include <pthread.h>
#include <semaphore.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <syslog.h>
#include <unistd.h>
#include <wasi/libc.h>
#include <wasi/waffle_fork_call.h>
#include <wasi/waffle_posix.h>

enum { PAGE = 65536, COVER = 2 * PAGE, RW = PROT_READ | PROT_WRITE };
// Files 0 and 1 stand for each other's grown range, so two moves can cross.
enum { FILES = 4, FIRST_FD = 40, SLOTS = 12 };
// More answers than a call gets that neither waits nor changes anything.
enum { SPIN = 1000 };

// One copy per file. `changing` is the kernel's own mark, not libc's claim.
static struct file {
  char *base;
  void *shadow;
  int references;
  bool changing;
} files[FILES];
static pthread_mutex_t host = PTHREAD_MUTEX_INITIALIZER;

// The file that each descriptor leads to now.
static int leads_to[FILES] = {0, 1, 2, 3};

// The next call of this kind on this file stops at one of these points, or
// the one after `skip` others.
enum point { NOWHERE, ANSWERED, CHANGING, FINISHED };
static struct {
  enum point point;
  uint32_t op;
  struct file *file;
  int skip;
} stop;
static sem_t stopped, resume, waiting;
static int calls[__WAFFLE_SYNC + 1];
static bool crossing;
static _Thread_local bool crossed, watched;
static _Thread_local int answers;

// The lowest free slot comes first, so a freed address is used again at once
// and two copies without a twin are neighbors.
static _Alignas(PAGE) char arena[SLOTS][COVER];
static bool used[SLOTS];
int __real_posix_memalign(void **, size_t, size_t);
int __wrap_posix_memalign(void **ptr, size_t alignment, size_t bytes) {
  if (alignment != PAGE || bytes != COVER)
    return __real_posix_memalign(ptr, alignment, bytes);
  assert(!pthread_mutex_lock(&host));
  int slot = 0;
  while (used[slot])
    assert(++slot < SLOTS);
  used[slot] = true;
  *ptr = arena[slot];
  return pthread_mutex_unlock(&host);
}

void __real_free(void *);
void __wrap_free(void *ptr) {
  size_t slot = ((char *)ptr - arena[0]) / COVER;
  if ((char *)ptr < arena[0] || slot >= SLOTS) {
    __real_free(ptr);
    return;
  }
  assert(!pthread_mutex_lock(&host));
  for (int i = 0; i < FILES; i++)
    assert(files[i].base != ptr && files[i].shadow != ptr);
  assert(used[slot]);
  used[slot] = false;
  assert(!pthread_mutex_unlock(&host));
}

// Report when a watched call waits for a claim. libc's own locks name no clock,
// and the only other lock that such a call takes is the host's.
int __real___wasilibc_futex_wait(volatile int *, int, clockid_t,
                                 const struct timespec *, unsigned);
int __wrap___wasilibc_futex_wait(volatile int *addr, int value, clockid_t clock,
                                 const struct timespec *at, unsigned flags) {
  char *lock = (char *)&host;
  bool in_host = (char *)addr >= lock && (char *)addr < lock + sizeof(host);
  if (clock && !in_host)
    answers = 0;
  if (watched && clock && !in_host)
    assert(!sem_post(&waiting));
  return __real___wasilibc_futex_wait(addr, value, clock, at, flags);
}

static struct file *file_at(void *ptr) {
  for (int i = 0; i < FILES; i++)
    if (files[i].base && (char *)ptr - files[i].base < COVER &&
        (char *)ptr >= files[i].base)
      return files + i;
  assert(!"a file for this address");
  return NULL;
}

static void stop_at(enum point point, uint32_t op, struct file *file) {
  if (stop.point != point || stop.op != op || stop.file != file)
    return;
  if (stop.skip) {
    stop.skip--;
    return;
  }
  stop.point = NOWHERE;
  assert(!pthread_mutex_unlock(&host));
  assert(!sem_post(&stopped) && !sem_wait(&resume));
  assert(!pthread_mutex_lock(&host));
}

// Both movers hold their source before either sees the other's copy.
static void cross(uint32_t op) {
  if (!crossing || crossed || op != __WAFFLE_REMAP)
    return;
  crossed = true;
  assert(!pthread_mutex_unlock(&host));
  assert(!sem_post(&stopped) && !sem_wait(&resume));
  assert(!pthread_mutex_lock(&host));
}

static bool taken(void *ptr) {
  for (int i = 0; i < FILES; i++)
    if (files[i].base == ptr || files[i].shadow == ptr)
      return true;
  return false;
}

static int adopt(struct file *f, uint32_t prot, void *copy, void *twin) {
  if (f->base && (copy != f->base || (f->shadow && twin != f->shadow)))
    return EAGAIN;
  if (!f->base && taken(copy))
    return EINVAL;
  assert(copy && (twin || !(prot & PROT_WRITE)));
  f->base = copy;
  if (twin)
    f->shadow = twin;
  return 0;
}

static bool release(struct file *f) {
  assert(f->references > 0);
  if (--f->references)
    return false;
  f->base = f->shadow = NULL;
  return true;
}

static int answer(uint32_t op, struct file *source, struct file *target,
                  uint32_t prot, void *copy, void *twin, uint32_t capacity,
                  __waffle_mapping_t *out) {
  bool query = op <= __WAFFLE_PROTECT && !capacity;
  // libc lets one operation at a time use a copy that it knows.
  assert(!source || !source->changing);
  assert(++answers < SPIN);
  if (target->changing)
    return EAGAIN;
  *out = (__waffle_mapping_t){
      .bytes = COVER, .base = target->base, .shadow = target->shadow};
  if (query) {
    cross(op);
    stop_at(ANSWERED, op, target);
    return 0;
  }
  int error = op <= __WAFFLE_PROTECT ? adopt(target, prot, copy, twin) : 0;
  if (error)
    return error;
  calls[op]++;
  answers = 0;
  target->changing = true;
  stop_at(CHANGING, op, target);
  assert(!pthread_mutex_unlock(&host));
  assert(!pthread_mutex_lock(&host));
  target->changing = false;
  out->base = target->base;
  out->shadow = target->shadow;
  if (op == __WAFFLE_MAP || (op == __WAFFLE_REMAP && source != target))
    target->references++;
  if (op == __WAFFLE_UNMAP || (op == __WAFFLE_REMAP && source != target))
    out->released = release(source);
  // The kernel is done, but the caller has not heard of it.
  stop_at(FINISHED, op, target);
  return 0;
}

__wasi_errno_t __waffle_mmap_shared_hook(uint32_t op, int fd, int64_t offset,
                                         uint32_t length, uint32_t prot,
                                         void *old, uint32_t old_length,
                                         void *copy, void *twin,
                                         uint32_t capacity,
                                         __waffle_mapping_t *out) {
  assert(!offset && op >= __WAFFLE_MAP && op <= __WAFFLE_SYNC);
  assert(!pthread_mutex_lock(&host));
  struct file *source = old ? file_at(old) : NULL;
  struct file *target = source;
  if (op == __WAFFLE_MAP) {
    assert(!old && !old_length && fd >= FIRST_FD && fd < FIRST_FD + FILES);
    target = files + leads_to[fd - FIRST_FD];
  } else {
    assert(source && fd == -1 && old_length && old_length % PAGE == 0);
  }
  if (op == __WAFFLE_REMAP && crossing)
    target = files + (source == files);
  int error = answer(op, source, target, prot, copy, twin, capacity, out);
  assert(!pthread_mutex_unlock(&host));
  return error;
}

// As in threaded-fork-tz.c, a successful reservation resumes the parent.
enum { CHILD_PID = 17 };
static int reservations, resumed = CHILD_PID;
static atomic_int fork_calls;
int32_t __waffle_rp_signal(int32_t sig, int32_t mode) { return 0; }
int32_t __waffle_rp_fork_reserve(void) {
  reservations++;
  return 0;
}
int32_t __wafflify_suspend(int32_t arena, int32_t len) { return 1; }
int32_t __waffle_rp_fork_resume(void) { return resumed; }
int32_t __waffle_rp_fork_call(const void *record) {
  fork_calls++;
  return CHILD_PID;
}

static char *map_file(int file, size_t length, int prot) {
  char *p = mmap(NULL, length, prot, MAP_SHARED, FIRST_FD + file, 0);
  assert(p != MAP_FAILED);
  return p;
}

// One call by a second thread, and what it has to return.
enum action { UNMAP, SYNC, PROTECT, DOWNGRADE, GROW, SHRINK, MAP, ACTIONS };
struct call {
  enum action action;
  char *at;
  size_t length;
  int file;
  int prot;
  bool watched;
  char *result;
  pthread_t thread;
};

static void *run_call(void *arg) {
  struct call *c = arg;
  watched = c->watched;
  switch (c->action) {
  case UNMAP:
    assert(!munmap(c->at, c->length));
    return NULL;
  case SYNC:
    assert(!msync(c->at, c->length, MS_SYNC));
    return NULL;
  case PROTECT:
    assert(!mprotect(c->at, c->length, RW));
    return NULL;
  case DOWNGRADE:
    assert(!mprotect(c->at, c->length, PROT_READ));
    return NULL;
  case GROW:
    c->result = mremap(c->at, PAGE, COVER, MREMAP_MAYMOVE);
    assert(c->result != MAP_FAILED);
    return NULL;
  case SHRINK:
    assert(mremap(c->at, c->length, PAGE, 0) == c->at);
    return NULL;
  case MAP:
    c->result = map_file(c->file, c->length, c->prot);
    return NULL;
  default:
    assert(!"an action");
    return NULL;
  }
}

static void start(struct call *c) {
  assert(!pthread_create(&c->thread, NULL, run_call, c));
}

static void finish(struct call *c) { assert(!pthread_join(c->thread, NULL)); }

static void arm(enum point point, uint32_t op, int file) {
  assert(stop.point == NOWHERE);
  stop.op = op;
  stop.file = files + file;
  stop.point = point;
}

static void drain(sem_t *sem) {
  while (!sem_trywait(sem)) {
  }
}

static void check_unused(void) {
  for (int i = 0; i < FILES; i++)
    assert(!files[i].base && !files[i].references && !files[i].changing);
  for (int i = 0; i < SLOTS; i++)
    assert(!used[i]);
}

// A holder that has yet to hear from the host, and an alias in every call.
static void waits_for(uint32_t op, enum action action) {
  struct call holder = {.action = op == __WAFFLE_SYNC ? SYNC : UNMAP};
  struct call alias = {
      .action = action, .length = COVER, .prot = RW, .watched = true};
  size_t length = action == GROW ? PAGE : COVER;
  char *kept = map_file(0, PAGE, RW);
  holder.at = map_file(0, PAGE, RW);
  holder.length = PAGE;
  alias.at = map_file(0, length, RW);
  assert(kept == holder.at && kept == alias.at && files[0].references == 3);

  drain(&waiting);
  arm(FINISHED, op, 0);
  start(&holder);
  assert(!sem_wait(&stopped));
  start(&alias);
  assert(!sem_wait(&waiting));
  // Neither a fork nor unrelated memory waits for the claim.
  int reserved = reservations;
  assert(fork() == -1 && errno == EAGAIN && reservations == reserved);
  char *other = mmap(NULL, 1, PROT_WRITE, MAP_ANON | MAP_PRIVATE, -1, 0);
  assert(other != MAP_FAILED && !munmap(other, 1));
  char *file = map_file(1, PAGE, RW);
  assert(!msync(file, PAGE, MS_SYNC) && !munmap(file, PAGE));
  assert(!sem_post(&resume));
  finish(&holder);
  finish(&alias);
  assert(fork() == CHILD_PID && reservations == reserved + 1);

  if (action == GROW || action == MAP)
    assert(alias.result == kept);
  if (action == MAP)
    assert(!munmap(alias.result, COVER));
  if (action != UNMAP)
    assert(!munmap(alias.at, action == SHRINK ? PAGE : COVER));
  if (op == __WAFFLE_SYNC)
    assert(!munmap(holder.at, PAGE));
  assert(files[0].references == 1 && !munmap(kept, PAGE));
  check_unused();
}

// The kernel works on a copy that libc has no claim for: a first mmap does, or
// has not recorded its result. The second mmap asks, pauses and asks again.
static void pauses_for(enum point point, enum action action) {
  struct call holder = {.action = action, .length = PAGE, .prot = RW};
  struct call alias = {
      .action = MAP, .length = PAGE, .prot = RW, .watched = true};
  if (action == SYNC)
    holder.at = map_file(0, PAGE, RW);
  drain(&waiting);
  arm(point, action == SYNC ? __WAFFLE_SYNC : __WAFFLE_MAP, 0);
  start(&holder);
  assert(!sem_wait(&stopped));
  start(&alias);
  assert(!sem_wait(&waiting) && !sem_wait(&waiting));
  assert(!sem_post(&resume));
  finish(&holder);
  finish(&alias);
  assert(alias.result == (action == SYNC ? holder.at : holder.result));
  assert(files[0].references == 2);
  assert(!munmap(alias.result, PAGE) && !munmap(alias.result, PAGE));
  check_unused();
}

static int child(void *argument) { return 0; }
static void *call_fork(void *arg) {
  watched = true;
  assert(__waffle_fork_call(child, NULL) == CHILD_PID);
  assert(!sem_post(&waiting));
  return arg;
}

// The copy of the memory must not have a claim of a thread that it lacks.
static void fork_call_waits(void) {
  pthread_t caller;
  struct call holder = {.action = SYNC, .length = PAGE};
  holder.at = map_file(0, PAGE, RW);
  drain(&waiting);
  arm(FINISHED, __WAFFLE_SYNC, 0);
  start(&holder);
  assert(!sem_wait(&stopped));
  assert(__waffle_fork_call(child, NULL) == -1 && errno == EAGAIN);
  // This hangs if the refused fork kept the lock of syslog.
  assert(setlogmask(0) == LOG_UPTO(LOG_DEBUG));
  assert(!pthread_create(&caller, NULL, call_fork, NULL));
  assert(!sem_wait(&waiting) && !fork_calls);
  assert(!sem_post(&resume));
  finish(&holder);
  assert(!pthread_join(caller, NULL) && fork_calls == 1);
  assert(!munmap(holder.at, PAGE));
  check_unused();
}

// The caller goes on as the child, with the mappings of the parent.
static void child_keeps_mappings(void) {
  char *first = map_file(0, COVER, RW);
  char *second = map_file(0, PAGE, RW);
  first[PAGE] = 'g';
  resumed = 0;
  assert(fork() == 0);
  resumed = CHILD_PID;
  assert(first == second && first[PAGE] == 'g');
  assert(!munmap(first + PAGE, PAGE) && !msync(second, PAGE, MS_SYNC));
  assert(mremap(second, PAGE, COVER, MREMAP_MAYMOVE) == second);
  assert(files[0].references == 2);
  assert(!munmap(second, COVER) && files[0].references == 1);
  assert(!munmap(first, PAGE));
  check_unused();
  waits_for(__WAFFLE_SYNC, MAP);
}

// A sync of two copies waits for the second and must not keep the first.
static void range_keeps_nothing(void) {
  char *first = map_file(0, COVER, PROT_READ);
  char *second = map_file(1, COVER, PROT_READ);
  assert(second == first + COVER);
  struct call holder = {.action = SYNC, .at = second, .length = COVER};
  struct call range = {
      .action = SYNC, .at = first, .length = 2 * COVER, .watched = true};
  drain(&waiting);
  arm(FINISHED, __WAFFLE_SYNC, 1);
  start(&holder);
  assert(!sem_wait(&stopped));
  start(&range);
  assert(!sem_wait(&waiting));
  assert(!msync(first, COVER, MS_SYNC));
  int before = calls[__WAFFLE_SYNC];
  assert(!sem_post(&resume));
  finish(&holder);
  finish(&range);
  assert(calls[__WAFFLE_SYNC] == before + 2);
  assert(!munmap(first, COVER) && !munmap(second, COVER));
  check_unused();
}

static void crossed_moves(void) {
  char *kept[2];
  struct call moves[2];
  for (int i = 0; i < 2; i++) {
    kept[i] = map_file(i, PAGE, RW);
    moves[i] = (struct call){.action = GROW, .at = map_file(i, PAGE, RW)};
  }
  crossing = true;
  start(moves);
  start(moves + 1);
  assert(!sem_wait(&stopped) && !sem_wait(&stopped));
  assert(!sem_post(&resume) && !sem_post(&resume));
  finish(moves);
  finish(moves + 1);
  crossing = false;
  assert(moves[0].result == kept[1] && moves[1].result == kept[0]);
  assert(files[0].references == 2 && files[1].references == 2);
  for (int i = 0; i < 2; i++) {
    assert(!munmap(moves[i].result, COVER));
    assert(!munmap(kept[i], PAGE));
  }
  check_unused();
}

// After the answer for one file, its copy goes and another file gets the
// address with the same size and twin. A move asks for file 0 from file 1.
static void address_used_again(enum action action) {
  char *old = map_file(0, PAGE, RW);
  void *shadow = files[0].shadow;
  struct call user = {.action = action, .length = PAGE, .prot = RW};
  crossing = action == GROW;
  if (crossing)
    user.at = map_file(1, PAGE, RW);
  else
    arm(ANSWERED, __WAFFLE_MAP, 0);
  start(&user);
  assert(!sem_wait(&stopped));
  assert(!munmap(old, PAGE) && !files[0].base);
  char *other = map_file(2, PAGE, RW);
  assert(other == old && files[2].shadow == shadow);
  other[0] = 'g';
  assert(!sem_post(&resume));
  finish(&user);
  crossing = false;
  assert(user.result == files[0].base && user.result != other);
  assert(files[0].references == 1 && files[2].references == 1);
  assert(!files[1].base && other[0] == 'g' && !munmap(other, PAGE));
  assert(!munmap(user.result, action == GROW ? COVER : PAGE));
  check_unused();
}

// After the last query the descriptor leads to a file without a copy. For a
// reader, a seal on its own file does the same: the copy no longer fits it.
static void changed_after_query(int prot) {
  char *old = map_file(0, PAGE, RW);
  old[0] = 'g';
  struct call mapper = {.action = MAP, .length = PAGE, .prot = prot};
  arm(ANSWERED, __WAFFLE_MAP, 0);
  stop.skip = 1;
  start(&mapper);
  assert(!sem_wait(&stopped));
  leads_to[0] = 2;
  assert(!sem_post(&resume));
  finish(&mapper);
  leads_to[0] = 0;
  assert(mapper.result == files[2].base && mapper.result != old);
  assert(files[0].references == 1 && files[2].references == 1);
  assert(files[0].base == old && old[0] == 'g');
  assert(!munmap(mapper.result, PAGE) && !munmap(old, PAGE));
  check_unused();
}

// Every thread maps, syncs and unmaps one file, with no control over the order.
enum { POOL = 4, TURNS = 200 };
static void *pool_thread(void *arg) {
  for (int i = 0; i < TURNS; i++) {
    char *p = map_file(3, PAGE, i % 2 ? RW : PROT_READ);
    assert(!msync(p, PAGE, MS_SYNC));
    assert(!mprotect(p, PAGE, i % 3 ? RW : PROT_READ));
    p = mremap(p, PAGE, COVER, MREMAP_MAYMOVE);
    assert(p != MAP_FAILED && mremap(p, COVER, PAGE, 0) == p);
    assert(!munmap(p, PAGE));
  }
  return arg;
}

// The same with two ranges that overlap, in pieces.
static void *pieces_thread(void *arg) {
  for (int i = 0; i < TURNS; i++) {
    size_t length = i % 3 ? COVER : PAGE;
    char *p = map_file(3, length, RW);
    char *last = p + length - PAGE;
    assert(!mprotect(last, PAGE, PROT_READ));
    assert(!msync(p, length, MS_SYNC));
    assert(!munmap(last, PAGE));
    assert(last == p || !munmap(p, PAGE));
  }
  return arg;
}

static void pool(void *(*work)(void *)) {
  pthread_t threads[POOL];
  for (int i = 0; i < POOL; i++)
    assert(!pthread_create(threads + i, NULL, work, NULL));
  for (int i = 0; i < POOL; i++)
    assert(!pthread_join(threads[i], NULL));
  check_unused();
}

int main(void) {
  assert(!sem_init(&stopped, 0, 0) && !sem_init(&resume, 0, 0));
  assert(!sem_init(&waiting, 0, 0));
  for (enum action action = UNMAP; action < ACTIONS; action++) {
    waits_for(__WAFFLE_SYNC, action);
    waits_for(__WAFFLE_UNMAP, action);
  }
  pauses_for(CHANGING, MAP);
  pauses_for(FINISHED, MAP);
  pauses_for(CHANGING, SYNC);
  fork_call_waits();
  range_keeps_nothing();
  crossed_moves();
  address_used_again(MAP);
  address_used_again(GROW);
  changed_after_query(RW);
  changed_after_query(PROT_READ);
  pool(pool_thread);
  pool(pieces_thread);
  child_keeps_mappings();
  return 0;
}
