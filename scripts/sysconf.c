// Every name that <unistd.h> has for sysconf gives a value of 0 or more, or -1.
// sysconf's table has markers for values that it computes, and none of them may
// come out. names.h has the header's names. The page counts are what sysinfo
// says, and -1 without a host for it. With -DFAKE_SYSINFO the guest is that
// host itself. In Waffle, linked with waffle-process.o, the kernel is.
// The space for arguments is the kernel's limit, and the number of thread keys
// is the one that a program can really make. The kernel can't send real-time
// signals, so their number stays -1.
#include <errno.h>
#include <limits.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/param.h>
#include <sys/sysinfo.h>
#include <unistd.h>
#include <wasi/waffle_limits.h>

#define UNTOUCHED 12345

static const struct {
  const char *name;
  int value;
} names[] = {
#define NAME(name) {#name, name},
#include "names.h"
};
enum { NAMES = sizeof names / sizeof *names };
static int failures;

static void expect(const char *what, long got, long wanted) {
  if (got == wanted) return;
  printf("FAIL %s: %ld, not %ld\n", what, got, wanted);
  failures++;
}

static void every_name(void) {
  for (int at = 0; at < NAMES; at++) {
    long value = sysconf(names[at].value);
    if (value >= -1) continue;
    printf("FAIL %s: %ld\n", names[at].name, value);
    failures++;
  }
  // Also the numbers without a name.
  for (int number = -2; number < 1000; number++)
    if (sysconf(number) < -1) expect("a number", number, -1);
}

// No header has a number that a program could take instead. GNU find doesn't
// compile where <sys/param.h> has NCARGS and <limits.h> has no ARG_MAX.
static void arguments(void) {
#if defined ARG_MAX || defined NCARGS
#error "the headers must not define ARG_MAX or NCARGS"
#endif
  expect("_SC_ARG_MAX", sysconf(_SC_ARG_MAX), WAFFLE_ARG_MAX);
}

static void signals_and_keys(void) {
  expect("_SC_RTSIG_MAX", sysconf(_SC_RTSIG_MAX), -1);
  pthread_key_t key;
  long made = 0;
  while (made <= PTHREAD_KEYS_MAX && !pthread_key_create(&key, NULL)) made++;
  expect("_SC_THREAD_KEYS_MAX", sysconf(_SC_THREAD_KEYS_MAX), made);
}

static void pages(const char *what, long total, long available) {
  char text[64];
  errno = UNTOUCHED;
  snprintf(text, sizeof text, "%s, _SC_PHYS_PAGES", what);
  expect(text, sysconf(_SC_PHYS_PAGES), total);
  snprintf(text, sizeof text, "%s, _SC_AVPHYS_PAGES", what);
  expect(text, sysconf(_SC_AVPHYS_PAGES), available);
  snprintf(text, sizeof text, "%s, get_phys_pages", what);
  expect(text, get_phys_pages(), total);
  snprintf(text, sizeof text, "%s, get_avphys_pages", what);
  expect(text, get_avphys_pages(), available);
  snprintf(text, sizeof text, "%s, errno", what);
  expect(text, errno, UNTOUCHED);
}

#if defined FAKE_SYSINFO
#include <wasi/waffle_posix.h>

static struct sysinfo record;
static __wasi_errno_t error;
__wasi_errno_t __waffle_sysinfo_hook(struct sysinfo *out) {
  if (error) return error;
  *out = record;
  return 0;
}

static void page_counts(void) {
  enum { MIB = 1 << 20, IN_A_MIB = MIB / (64 << 10) };
  record = (struct sysinfo){.totalram = 64 * MIB, .freeram = 8 * MIB, .bufferram = 2 * MIB, .mem_unit = 1};
  pages("in bytes", 64 * IN_A_MIB, 10 * IN_A_MIB);
  record.mem_unit = 0;
  pages("without a unit", 64 * IN_A_MIB, 10 * IN_A_MIB);
  // 4 GiB don't fit in 32 bits.
  record = (struct sysinfo){.totalram = 1 << 20, .freeram = 1 << 19, .mem_unit = 4096};
  pages("in pages of 4 KiB", 4096 * IN_A_MIB, 2048 * IN_A_MIB);
  record = (struct sysinfo){.totalram = 1, .freeram = 3u << 30, .bufferram = 3u << 30, .mem_unit = 1};
  pages("a sum beyond 32 bits", 0, 6144 * IN_A_MIB);
  record = (struct sysinfo){.totalram = ULONG_MAX, .freeram = ULONG_MAX, .mem_unit = UINT_MAX};
  pages("more than a long", LONG_MAX, LONG_MAX);
  error = ENOSYS;
  pages("a host without it", -1, -1);
  error = EIO;
  pages("a host that fails", -1, -1);
}
#else
static void page_counts(void) {
  struct sysinfo info;
  if (sysinfo(&info) != 0) {
    expect("errno of sysinfo", errno, ENOSYS);
    pages("without a host", -1, -1);
    return;
  }
  unsigned long long page = (unsigned long long)sysconf(_SC_PAGESIZE);
  unsigned long long available = (unsigned long long)info.freeram + info.bufferram;
  printf("%llu bytes, %llu available\n", (unsigned long long)info.totalram * info.mem_unit,
         available * info.mem_unit);
  pages("as sysinfo", (long)(info.totalram * (unsigned long long)info.mem_unit / page),
        (long)(available * info.mem_unit / page));
}
#endif

int main(void) {
  every_name();
  arguments();
  signals_and_keys();
  page_counts();
  if (failures) return 1;
  puts("sysconf ok");
  return 0;
}
