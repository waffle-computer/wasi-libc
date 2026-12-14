// Verify fork() on a completely cold dlmalloc heap (mparams.magic == 0,
// gm->top == NULL, zero prior malloc/pthread_atfork calls) works on both
// parent and child branches and supports subsequent allocation and growth.
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int next_resume;

static void require(int cond) {
  if (!cond) __builtin_trap();
}

int32_t __waffle_rp_signal(int32_t sig, int32_t mode) {
  (void)sig;
  (void)mode;
  return 0;
}
int32_t __waffle_rp_fork_reserve(void) { return 0; }
int32_t __wafflify_suspend(int32_t arena, int32_t len) {
  (void)arena;
  (void)len;
  return 1;
}
int32_t __waffle_rp_fork_resume(void) { return next_resume; }

int main(int argc, char **argv) {
  require(argc == 2);
  next_resume = strcmp(argv[1], "child") == 0 ? 0 : 55;

  // Cold heap fork: zero allocations have occurred before this call.
  pid_t pid = fork();
  require(pid == next_resume);

  // Post-fork allocation and linear-memory growth must succeed cleanly.
  unsigned char *small = malloc(64);
  require(small != NULL);
  memset(small, 0x3c, 64);

  size_t big_len = 256 * 1024;
  unsigned char *big = calloc(1, big_len);
  require(big != NULL && big[0] == 0 && big[big_len - 1] == 0);
  big[0] = 0x77;
  big[big_len - 1] = 0x88;
  require(small[0] == 0x3c && small[63] == 0x3c);

  free(big);
  free(small);
  return 0;
}
