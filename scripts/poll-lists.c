// poll, ppoll and select with long lists of descriptors, in a program whose
// stacks have 64 KiB, the linker's default. A scripted host answers the waits
// and delivers signals as Waffle does.
//
// "main", "both" and "thread" have more entries than fit on the stack.
// "handler" lets handlers poll while malloc is interrupted and during a wait.
// "limits" and "stock" are the calls that fail. "cancel" ends waits for good.
#define _GNU_SOURCE
#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/select.h>
#include <wasi/api.h>
#include <wasi/waffle_posix.h>
#include <wasi/waffle_signal_modes.h>
#ifdef __wasm_atomics__
#include <pthread.h>
#endif

enum { FD = 3, MOST = 1024, MANY = 1000, SHORT = 8, GROWTH = 4 << 20, BESIDE = 256 << 10 };

static struct pollfd all[MOST], others[MOST];
static int failures;

static void check(const char *what, int condition) {
  if (condition) return;
  printf("FAIL %s (errno %d)\n", what, errno);
  failures++;
}

// The memory that libc has for lists, as the number of blocks.
static int allocations, blocks, refuses;
void *__real_malloc(size_t);
void *__wrap_malloc(size_t size) {
  if (refuses) return NULL;
  __atomic_add_fetch(&allocations, 1, __ATOMIC_SEQ_CST);
  __atomic_add_fetch(&blocks, 1, __ATOMIC_SEQ_CST);
  return __real_malloc(size);
}
void __real_free(void *);
void __wrap_free(void *block) {
  if (block) __atomic_sub_fetch(&blocks, 1, __ATOMIC_SEQ_CST);
  __real_free(block);
}

#ifndef STOCK
__wasi_eventtype_t __waffle_poll_fd_state_hook(void) { return __WAFFLE_EVENTTYPE_FD_STATE; }
#endif

// The scripted kernel: one signal at a time, and none in a critical section.
static int critical, pending, handled;
extern int32_t __waffle_signal_dispatch(void);
static void deliver(void) {
  if (critical || !pending) return;
  critical++;
  __waffle_signal_dispatch();
  critical = 0;
}
int __waffle_runtime_signal(int sig, int mode) {
  if (sig) return 0;
  if (mode == RP_SIGNAL_CRITICAL_ENTER) critical++;
  if (mode == RP_SIGNAL_CRITICAL_EXIT || mode == RP_SIGNAL_CRITICAL_EXIT_DISPATCH) critical--;
  if (mode == RP_SIGNAL_CRITICAL_EXIT_DISPATCH) deliver();
  return 0;
}
int __waffle_runtime_claim_signal(void *info) {
  (void)info;
  int sig = pending;
  pending = 0;
  return sig;
}
int __waffle_runtime_signal_mask(int how, const uint64_t *set, uint64_t *old) {
  (void)how;
  (void)set;
  if (old) *old = 0;
  return 0;
}

// What happens in the next wait. Every other wait finds all entries ready.
enum event { READY, SIGNAL, CANCEL } next;
static uint32_t waits, asked;
static int32_t answer(const __wasi_subscription_t *in, __wasi_event_t *out, uint32_t count,
                      __wasi_size_t *ready) {
  enum event now = next;
  next = READY;
  waits++;
  asked = count;
  if (now == SIGNAL) {
    pending = SIGUSR1;
    deliver();
    return __WASI_ERRNO_INTR;
  }
#ifdef __wasm_atomics__
  if (now == CANCEL) {
    pthread_cancel(pthread_self());
    return __WASI_ERRNO_INTR;
  }
#endif
  __wasi_size_t n = 0;
  for (uint32_t i = 0; i < count; i++) {
    if (in[i].u.tag == __WASI_EVENTTYPE_CLOCK) continue;
    int reads = in[i].u.tag == __WASI_EVENTTYPE_FD_READ;
    out[n] = (__wasi_event_t){.userdata = in[i].userdata, .type = in[i].u.tag};
    out[n].fd_readwrite.flags = __WAFFLE_EVENTRWFLAGS_REVENTS |
                                (reads ? __WAFFLE_EVENTRWFLAGS_IN : __WAFFLE_EVENTRWFLAGS_OUT);
    n++;
  }
  *ready = n;
  return 0;
}
int32_t __wrap___imported_wasi_snapshot_preview1_poll_oneoff(int32_t in, int32_t out,
                                                             int32_t count, int32_t ready) {
  return answer((const __wasi_subscription_t *)in, (__wasi_event_t *)out, (uint32_t)count,
                (__wasi_size_t *)ready);
}

static int all_right(struct pollfd *entries, int count, short events) {
  for (int i = 0; i < count; i++) entries[i] = (struct pollfd){.fd = FD, .events = events};
  int before = __atomic_load_n(&blocks, __ATOMIC_SEQ_CST);
  int ready = poll(entries, count, 0), right = 0;
  for (int i = 0; i < count; i++) right += entries[i].revents == events;
  return ready == count && right == count && __atomic_load_n(&blocks, __ATOMIC_SEQ_CST) == before;
}

static void poll_in_main(void) {
  check("100 entries", all_right(all, 100, POLLIN));
  check("300 entries", all_right(all, 300, POLLIN));
  check("600 entries", all_right(all, 600, POLLIN));
  check("1000 entries", all_right(all, MANY, POLLIN));
  check("1024 entries", all_right(all, MOST, POLLIN));
  int before = allocations;
  check("8 entries for both directions", all_right(all, SHORT, POLLIN | POLLOUT));
  check("a short list allocates nothing", allocations == before);
}

static void fill(fd_set *set, int count) {
  FD_ZERO(set);
  for (int fd = 0; fd < count; fd++) FD_SET(fd, set);
}
static void poll_both_ways(void) {
  check("512 entries for both directions", all_right(all, 512, POLLIN | POLLOUT));
  check("they are 1025 questions with the timeout", asked == 2 * 512 + 1);
  check("1000 entries for both directions", all_right(all, MANY, POLLIN | POLLOUT));

  static fd_set in, out, except;
  struct timeval now = {0};
  fill(&in, 600);
  fill(&out, 600);
  int before = blocks;
  check("select with 600 for both directions",
        select(600, &in, &out, NULL, &now) == 1200 && FD_ISSET(599, &in) && FD_ISSET(599, &out));
  fill(&in, MOST);
  fill(&out, MOST);
  fill(&except, MOST);
  check("select with every descriptor in every set",
        select(MOST, &in, &out, &except, &now) == 2 * MOST && FD_ISSET(MOST - 1, &out));
  check("select gives its lists back", blocks == before);

  before = allocations;
  fill(&in, SHORT);
  check("select with 8", select(SHORT, &in, NULL, NULL, &now) == SHORT && allocations == before);
}

static void handle(int sig) {
  (void)sig;
  handled += all_right(others, MANY, POLLIN | POLLOUT);
}

// malloc asks for memory, and the host checks for signals there.
static int interrupts;
void *__real_sbrk(intptr_t);
void *__wrap_sbrk(intptr_t increment) {
  if (increment && interrupts) {
    interrupts = 0;
    pending = SIGUSR1;
    deliver();
    check("no handler runs inside malloc", pending && !handled);
  }
  return __real_sbrk(increment);
}

static void poll_in_handlers(void) {
  struct sigaction action = {.sa_handler = handle};
  check("sigaction", !sigaction(SIGUSR1, &action, NULL));
  interrupts = 1;
  void *block = malloc(GROWTH);
  check("malloc asked for memory", block && !interrupts);
  check("a handler that came during malloc polls after it", handled == 1);
  free(block);

  int before = blocks;
  next = SIGNAL;
  errno = 0;
  check("a handler ends the wait with a long list",
        poll(all, MANY, -1) == -1 && errno == EINTR && handled == 2);
  static fd_set in;
  fill(&in, MANY);
  next = SIGNAL;
  errno = 0;
  check("a handler ends select with a long list",
        select(MANY, &in, NULL, NULL, NULL) == -1 && errno == EINTR && handled == 3);
  check("both give their lists back", blocks == before);
}

static int fails_with(int error, struct pollfd *entries, nfds_t count) {
  errno = 0;
  return poll(entries, count, 0) == -1 && errno == error;
}
static void poll_beyond_limits(void) {
  waits = 0;
  check("more entries than descriptors", fails_with(EINVAL, NULL, MOST + 1));
  check("entries whose lists have no more than 32 bits of bytes",
        fails_with(EINVAL, NULL, SIZE_MAX / 160));
  check("entries whose questions overflow", fails_with(EINVAL, NULL, SIZE_MAX / 2 + 1));
  check("the largest number", fails_with(EINVAL, NULL, SIZE_MAX));
  static fd_set in;
  fill(&in, SHORT + 1);
  refuses = 1;
  check("no memory for poll", fails_with(ENOMEM, all, SHORT + 1));
  errno = 0;
  check("no memory for select",
        select(SHORT + 1, &in, NULL, NULL, NULL) == -1 && errno == ENOMEM && FD_ISSET(0, &in));
  check("a short list needs none", all_right(all, SHORT, POLLIN));
  refuses = 0;
  check("only the last one waited", waits == 1);
}

// A stock host has no limit for the entries, and no POLLRDHUP.
static void poll_on_stock_host(void) {
  static struct pollfd more[2 * MOST];
  check("2048 entries on a stock host", all_right(more, 2 * MOST, POLLIN));
  check("more than memory has room for", fails_with(EINVAL, NULL, SIZE_MAX / 2 + 1));
  for (int i = 0; i < MANY; i++) all[i] = (struct pollfd){.fd = FD, .events = POLLRDHUP};
  int before = blocks;
  check("a question that the host doesn't know", fails_with(ENOSYS, all, MANY));
  check("it gives its list back", blocks == before);
}

#ifdef __wasm_atomics__
int __waffle_thread_kill_hook(int local, int sig) {
  (void)local;
  (void)sig;
  return 0;
}

// A thread has as much stack as the main program.
static char *beside[2];
static void *poll_in_thread(void *count) {
  return (void *)(intptr_t)all_right(all, *(int *)count, POLLIN);
}
static int changed(void) {
  int count = 0;
  for (int b = 0; b < 2; b++)
    for (int i = 0; i < BESIDE; i++) count += beside[b][i] != 0x55;
  return count;
}
static void poll_in_threads(void) {
  int counts[] = {100, 300, MANY};
  for (int b = 0; b < 2; b++) beside[b] = memset(malloc(BESIDE), 0x55, BESIDE);
  for (int i = 0; i < 3; i++) {
    pthread_t thread;
    void *right = NULL;
    check("pthread_create", !pthread_create(&thread, NULL, poll_in_thread, &counts[i]));
    pthread_join(thread, &right);
    check("a thread polls", right != NULL);
    check("the memory beside its stack stays as it was", changed() == 0);
  }
}

static void *cancel_poll(void *unused) {
  (void)unused;
  next = CANCEL;
  poll(all, MANY, -1);
  return NULL;
}
static void *cancel_select(void *unused) {
  (void)unused;
  static fd_set in;
  fill(&in, MANY);
  next = CANCEL;
  select(MANY, &in, NULL, NULL, NULL);
  return NULL;
}
static void cancel_waits(void) {
  void *(*const waiting[])(void *) = {cancel_poll, cancel_select};
  // The first thread leaves what libc keeps for all of them.
  for (int round = 0, before = 0; round < 3; round++, before = blocks) {
    for (int i = 0; i < 2; i++) {
      pthread_t thread;
      void *result = NULL;
      check("pthread_create", !pthread_create(&thread, NULL, waiting[i], NULL));
      pthread_join(thread, &result);
      check("the wait is canceled", result == PTHREAD_CANCELED);
    }
    check("canceled waits give their lists back", round == 0 || blocks == before);
  }
}
#else
static void poll_in_threads(void) {}
static void cancel_waits(void) {}
#endif

int main(int argc, char **argv) {
  static const struct {
    const char *name;
    void (*run)(void);
  } parts[] = {
      {"main", poll_in_main},       {"both", poll_both_ways},      {"handler", poll_in_handlers},
      {"limits", poll_beyond_limits}, {"stock", poll_on_stock_host}, {"thread", poll_in_threads},
      {"cancel", cancel_waits},
  };
  for (size_t i = 0; i < sizeof parts / sizeof parts[0]; i++)
    if (argc == 2 && !strcmp(argv[1], parts[i].name)) {
      parts[i].run();
      if (!failures) puts("poll lists ok");
      return failures != 0;
    }
  puts("FAIL no such part");
  return 1;
}
