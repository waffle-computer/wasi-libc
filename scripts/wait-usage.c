// The time that wait3 and wait4 tell, with a kernel that answers what each part
// of the test asks for. waitpid and waitid must not ask for the time: they give
// the kernel room for 20 bytes only. Also which of Linux's wait options pass.
#define _GNU_SOURCE
#include <errno.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/wait.h>

#define CHECK(condition)                                                       \
  do {                                                                         \
    if (!(condition)) {                                                        \
      fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #condition);          \
      _Exit(1);                                                                \
    }                                                                          \
  } while (0)

enum { CHILD = 7, WUSAGE = 0x02000000, UNTOUCHED = 0x5a, STOP_SIGNAL = 19 };
// 2^32 seconds and a bit: no part of it may be cut to 32 bits.
#define SECONDS 4294967301
#define NANOSECONDS (SECONDS * UINT64_C(1000000000) + 987654321)

static int32_t pid, code, status_value, answer;
static int32_t asked_type, asked_id, asked_options;

int32_t __wrap___waffle_rp_waitid(int32_t idtype, int32_t id, int32_t options, void *out) {
  asked_type = idtype;
  asked_id = id;
  asked_options = options;
  if (answer < 0) return answer;
  CHECK((uintptr_t)out % 8 == 0 || !(options & WUSAGE));
  int32_t child[] = {pid, code, status_value, 0, pid ? SIGCHLD : 0};
  memcpy(out, child, sizeof child);
  uint64_t time = pid ? NANOSECONDS : 0;
  if (options & WUSAGE) memcpy((char *)out + 24, &time, sizeof time);
  return 0;
}

// The kernel must not see these options.
static void refused(int options) {
  siginfo_t info;
  asked_options = 0;
  errno = 0;
  CHECK(waitid(P_ALL, 0, &info, options) == -1 && errno == EINVAL && asked_options == 0);
  errno = 0;
  CHECK(waitpid(CHILD, NULL, options & ~WEXITED) == -1 && errno == EINVAL && asked_options == 0);
}

static struct rusage usage;

static void forget(void) { memset(&usage, UNTOUCHED, sizeof usage); }

static int untouched(void) {
  const unsigned char *bytes = (const unsigned char *)&usage;
  for (size_t i = 0; i < sizeof usage; ++i)
    if (bytes[i] != UNTOUCHED) return 0;
  return 1;
}

static int told(void) {
  return usage.ru_utime.tv_sec == SECONDS && usage.ru_utime.tv_usec == 987654 &&
         usage.ru_stime.tv_sec == 0 && usage.ru_stime.tv_usec == 0;
}

int main(void) {
  int status = 0;
  pid = CHILD;
  code = CLD_EXITED;
  status_value = 3;

  forget();
  CHECK(wait4(CHILD, &status, 0, &usage) == CHILD);
  CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 3 && told());
  CHECK(asked_type == P_PID && asked_id == CHILD && asked_options == (WEXITED | WUSAGE));

  forget();
  CHECK(wait3(NULL, WNOHANG, &usage) == CHILD && told());
  CHECK(asked_type == P_ALL && asked_options == (WEXITED | WNOHANG | WUSAGE));

  code = CLD_STOPPED;
  status_value = STOP_SIGNAL;
  forget();
  CHECK(wait4(CHILD, &status, WUNTRACED, &usage) == CHILD);
  CHECK(WIFSTOPPED(status) && WSTOPSIG(status) == STOP_SIGNAL && told());

  code = CLD_CONTINUED;
  forget();
  CHECK(wait4(CHILD, &status, WCONTINUED, &usage) == CHILD);
  CHECK(WIFCONTINUED(status) && told());

  // Without a place for it nobody asks for the time.
  CHECK(wait4(CHILD, &status, WCONTINUED, NULL) == CHILD);
  CHECK(asked_options == (WEXITED | WCONTINUED));
  CHECK(waitpid(CHILD, &status, WCONTINUED) == CHILD);
  CHECK(asked_options == (WEXITED | WCONTINUED));
  siginfo_t info;
  CHECK(waitid(P_ALL, 0, &info, WCONTINUED) == 0 && info.si_pid == CHILD);
  CHECK(asked_options == WCONTINUED);

  // Linux's __WALL and __WNOTHREAD don't reach the kernel. With threads libc
  // can't keep __WNOTHREAD's promise, so it refuses.
  CHECK(waitpid(CHILD, &status, __WALL | WCONTINUED) == CHILD);
  CHECK(asked_options == (WEXITED | WCONTINUED));
  CHECK(waitid(P_ALL, 0, &info, __WALL | WCONTINUED) == 0 && info.si_pid == CHILD);
  CHECK(asked_options == WCONTINUED);
#ifdef _REENTRANT
  refused(WEXITED | __WNOTHREAD);
#else
  CHECK(waitpid(CHILD, &status, __WNOTHREAD | WCONTINUED) == CHILD);
  CHECK(asked_options == (WEXITED | WCONTINUED));
#endif

  // Only wait3 and wait4 may ask for the time.
  refused(WEXITED | WUSAGE);
  refused(WEXITED | WUSAGE | __WALL);
  CHECK(waitid(P_ALL, 0, &info, WEXITED | WSTOPPED | WCONTINUED | WNOHANG | WNOWAIT) == 0);
  CHECK(asked_options == (WEXITED | WSTOPPED | WCONTINUED | WNOHANG | WNOWAIT));

  // No child is ready, and then none is left.
  pid = code = status_value = 0;
  forget();
  CHECK(wait4(-1, &status, WNOHANG, &usage) == 0 && untouched());
  answer = -ECHILD;
  errno = 0;
  CHECK(wait4(-1, &status, 0, &usage) == -1 && errno == ECHILD && untouched());

  puts("wait_usage ok");
  return 0;
}
