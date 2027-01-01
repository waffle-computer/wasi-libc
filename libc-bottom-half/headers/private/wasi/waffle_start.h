#ifndef __wasi_waffle_start_h
#define __wasi_waffle_start_h

// What execve and posix_spawn hand to Waffle's kernel. The kernel reads the
// record, the lists and the strings once, before the call can wait, so nobody
// can change them under it. A bad pointer is EFAULT, and more than
// WAFFLE_ARG_MAX or WAFFLE_ARG_STRING_MAX in <wasi/waffle_limits.h> is E2BIG.
#include <stddef.h>
#include <stdint.h>

struct fdop;

struct waffle_exec {
  const char *path;
  char *const *argv;
  char *const *envp;
};

// posix_spawn adds what the child does before its program starts.
struct waffle_spawn {
  struct waffle_exec exec;
  // Directories to look in, or NULL when `path` names the file itself.
  const char *search_path;
  // The file actions as musl keeps them: the newest first, linked by `next`.
  const struct fdop *actions;
  // Signal sets, or NULL to leave the mask and the ignored signals alone.
  const uint64_t *signal_mask;
  const uint64_t *signal_default;
  // POSIX_SPAWN_SETSID, _SETPGROUP and _RESETIDS, as <spawn.h> has them. The
  // child does these before the file actions, a new session first.
  uint32_t flags;
  // The group for POSIX_SPAWN_SETPGROUP, or 0 for one of the child's own.
  int32_t process_group;
};

// The size tells the kernel which record it gets.
_Static_assert(offsetof(struct waffle_exec, path) == 0 &&
                   offsetof(struct waffle_exec, argv) == 4 &&
                   offsetof(struct waffle_exec, envp) == 8 &&
                   sizeof(struct waffle_exec) == 12,
               "the kernel reads struct waffle_exec");
_Static_assert(offsetof(struct waffle_spawn, exec) == 0 &&
                   offsetof(struct waffle_spawn, search_path) == 12 &&
                   offsetof(struct waffle_spawn, actions) == 16 &&
                   offsetof(struct waffle_spawn, signal_mask) == 20 &&
                   offsetof(struct waffle_spawn, signal_default) == 24 &&
                   offsetof(struct waffle_spawn, flags) == 28 &&
                   offsetof(struct waffle_spawn, process_group) == 32 &&
                   sizeof(struct waffle_spawn) == 36,
               "the kernel reads struct waffle_spawn");

#endif
