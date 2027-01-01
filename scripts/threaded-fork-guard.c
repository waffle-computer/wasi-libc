// Verify recursion guard before __fork_prepare() and longjmp/siglongjmp unwind:
// 1. A direct recursive fork() or __waffle_fork_call() in prepare fails with EDEADLK without re-entering
//    prepare or taking locks / calling the kernel.
// 2. A caught longjmp inside prepare keeps the guard active so a subsequent
//    recursive fork() in the same prepare still fails with EDEADLK.
// 3. An escaping longjmp or siglongjmp out of prepare clears the guard so a
//    fresh fork() succeeds both at the same stack depth and from a deeper frame.
#include <errno.h>
#include <pthread.h>
#include <setjmp.h>
#include <stdint.h>
#include <unistd.h>
#include <wasi/waffle_fork_call.h>
#include <wasi/waffle_signal_modes.h>

enum mode {
  MODE_NORMAL = 0,
  MODE_RECURSE_DIRECT,
  MODE_CAUGHT_LONGJMP_THEN_RECURSE,
  MODE_ESCAPE_LONGJMP,
  MODE_ESCAPE_SIGLONGJMP,
};

static enum mode current_mode;
static int prepare_calls;
static int parent_calls;
static int child_calls;
static int reserve_calls;
static int defer_depth;
static int recursive_rc;
static int recursive_errno;
static jmp_buf outer_jmp;
static sigjmp_buf outer_sigjmp;

static void require(int cond) {
  if (!cond) __builtin_trap();
}

int32_t __waffle_runtime_signal(int32_t sig, int32_t mode) {
  (void)sig;
  (void)mode;
  return 0;
}

int32_t __waffle_runtime_signal_mask(int32_t how, const uint64_t *set, uint64_t *old) {
  (void)how;
  (void)set;
  if (old) *old = 0;
  return 0;
}

int32_t __waffle_rp_signal(int32_t sig, int32_t mode) {
  (void)sig;
  if (mode == RP_SIGNAL_CRITICAL_ENTER) defer_depth++;
  else if (mode == RP_SIGNAL_CRITICAL_EXIT_DISPATCH) defer_depth--;
  return 0;
}

int32_t __waffle_rp_fork_reserve(void) {
  reserve_calls++;
  return 0;
}

int32_t __wafflify_suspend(int32_t arena, int32_t len) {
  (void)arena;
  (void)len;
  return 1;
}

int32_t __waffle_rp_fork_resume(void) { return 77; }

int32_t __waffle_rp_fork_call(const void *record) {
  (void)record;
  return 78;
}

static int child(void *argument) {
  (void)argument;
  return 0;
}

static void recurse(void) {
  errno = 0;
  recursive_rc = fork();
  recursive_errno = errno;
  errno = 0;
  require(__waffle_fork_call(child, 0) == -1 && errno == EDEADLK);
}

static void on_prepare(void) {
  prepare_calls++;
  if (current_mode == MODE_RECURSE_DIRECT) {
    recurse();
    return;
  }
  if (current_mode == MODE_CAUGHT_LONGJMP_THEN_RECURSE) {
    jmp_buf inner;
    if (!setjmp(inner)) {
      longjmp(inner, 1);
    }
    recurse();
    return;
  }
  if (current_mode == MODE_ESCAPE_LONGJMP) {
    longjmp(outer_jmp, 1);
  }
  if (current_mode == MODE_ESCAPE_SIGLONGJMP) {
    siglongjmp(outer_sigjmp, 1);
  }
}

static void on_parent(void) { parent_calls++; }
static void on_child(void) { child_calls++; }

__attribute__((__noinline__)) static pid_t fork_from_deeper_frame(void) {
  volatile unsigned char pad[4096];
  pad[0] = 1;
  pad[sizeof pad - 1] = 2;
  (void)pad[0];
  return fork();
}

int main(void) {
  require(pthread_atfork(on_prepare, on_parent, on_child) == 0);

  // 1. Direct recursive fork() inside prepare.
  current_mode = MODE_RECURSE_DIRECT;
  require(fork() == 77);
  require(recursive_rc == -1 && recursive_errno == EDEADLK);
  require(prepare_calls == 1 && parent_calls == 1 && child_calls == 0);
  require(reserve_calls == 1 && defer_depth == 0);

  // 2. Caught longjmp inside prepare must NOT clear the active fork guard.
  current_mode = MODE_CAUGHT_LONGJMP_THEN_RECURSE;
  recursive_rc = 0;
  recursive_errno = 0;
  require(fork() == 77);
  require(recursive_rc == -1 && recursive_errno == EDEADLK);
  require(prepare_calls == 2 && parent_calls == 2 && reserve_calls == 2 && defer_depth == 0);

  // 3. Escaping longjmp out of prepare must NOT poison later fork() calls,
  //    neither at the same stack depth nor from a deeper stack frame.
  current_mode = MODE_ESCAPE_LONGJMP;
  if (!setjmp(outer_jmp)) {
    (void)fork();
    __builtin_trap();
  }
  require(prepare_calls == 3 && parent_calls == 2 && reserve_calls == 2 && defer_depth == 0);

  current_mode = MODE_NORMAL;
  require(fork_from_deeper_frame() == 77);
  require(prepare_calls == 4 && parent_calls == 3 && reserve_calls == 3 && defer_depth == 0);

  require(fork() == 77);
  require(prepare_calls == 5 && parent_calls == 4 && reserve_calls == 4 && defer_depth == 0);

  // 4. Escaping siglongjmp (both savemask=0 and savemask=1) also clears the guard.
  current_mode = MODE_ESCAPE_SIGLONGJMP;
  if (!sigsetjmp(outer_sigjmp, 1)) {
    (void)fork();
    __builtin_trap();
  }
  require(prepare_calls == 6 && parent_calls == 4 && reserve_calls == 4 && defer_depth == 0);

  current_mode = MODE_NORMAL;
  require(fork_from_deeper_frame() == 77);
  require(prepare_calls == 7 && parent_calls == 5 && reserve_calls == 5 && defer_depth == 0);

  // 5. __waffle_fork_call() has the same guard.
  current_mode = MODE_RECURSE_DIRECT;
  recursive_rc = recursive_errno = 0;
  require(__waffle_fork_call(child, 0) == 78);
  require(recursive_rc == -1 && recursive_errno == EDEADLK);
  require(prepare_calls == 8 && parent_calls == 6 && child_calls == 0);
  require(reserve_calls == 5 && defer_depth == 0);

  return 0;
}
