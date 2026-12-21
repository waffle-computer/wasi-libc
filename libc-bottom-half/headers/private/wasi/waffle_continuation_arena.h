#ifndef __wasi_waffle_continuation_arena_h
#define __wasi_waffle_continuation_arena_h

#include <stddef.h>
#include <stdint.h>
#include <wasi/api.h>

// Shared continuation capture arena and idle-sleep hook declarations for
// Waffle's opt-in continuation objects (waffle-continuation-fork.o and
// waffle-idle-sleep.o).

// Build-time intrinsic; the wafflify pass replaces it. It returns to libc only
// when the stack has been rewound.
__attribute__((__import_module__("wafflify"), __import_name__("suspend")))
extern int32_t __wafflify_suspend(int32_t arena, int32_t len);

#define WAFFLIFY_RESUMED 1

// Signed sentinel returned by runtime_proc.sleep_read and
// runtime_proc.sleep_ppoll to request a cooperative idle sleep yield.
// Disjoint from WASI errnos and OwnerRequestLane job-control sentinels.
#define __WAFFLE_SLEEP_YIELD_RC (-2048)

// The arena is a zeroed static buffer, so nothing is allocated between the
// prepare handlers and the capture. libc never reads or writes it: the pass
// writes its header, chunk headers and records. Test builds of the objects
// may set __WAFFLE_TEST_FORK_ARENA_BYTES to exercise the pass's chunk growth;
// the shipped objects always use 64 KiB.
#ifdef __WAFFLE_TEST_FORK_ARENA_BYTES
#define WAFFLE_FORK_ARENA_BYTES __WAFFLE_TEST_FORK_ARENA_BYTES
#else
#define WAFFLE_FORK_ARENA_BYTES (64 * 1024)
#endif
#define WAFFLE_FORK_ARENA_ALIGN 16
// The pass's 32-byte arena header and the first 16-byte chunk header.
#define WAFFLE_FORK_ARENA_HEADERS_BYTES 48

_Static_assert(WAFFLE_FORK_ARENA_BYTES % WAFFLE_FORK_ARENA_ALIGN == 0,
               "the fork arena size must be a multiple of its alignment");
_Static_assert(WAFFLE_FORK_ARENA_BYTES > WAFFLE_FORK_ARENA_HEADERS_BYTES,
               "the fork arena must hold the pass's headers and a record");

// Single shared capture arena. waffle-continuation-fork.o defines it strongly
// and waffle-idle-sleep.o defines it weakly, so either object links alone and
// linking both shares one arena buffer.
#ifdef __WAFFLE_CONTINUATION_ARENA_WEAK
__attribute__((__weak__, __visibility__("hidden"),
               __aligned__(WAFFLE_FORK_ARENA_ALIGN)))
#else
__attribute__((__visibility__("hidden"), __aligned__(WAFFLE_FORK_ARENA_ALIGN)))
#endif
extern uint8_t __waffle_fork_arena[WAFFLE_FORK_ARENA_BYTES];

#ifdef __wasip1__
// Opt-in cooperative idle sleep hooks defined strongly in waffle-idle-sleep.o.
// Ordinary links leave both weak references null with zero runtime_proc.sleep_*
// or wafflify.suspend imports.
#ifdef __WAFFLE_SLEEP_HOOKS_DEFINED
#define __WAFFLE_SLEEP_HOOK __attribute__((__visibility__("hidden")))
#else
#define __WAFFLE_SLEEP_HOOK __attribute__((__weak__, __visibility__("hidden")))
#endif

__WAFFLE_SLEEP_HOOK extern __wasi_errno_t
__waffle_sleep_read_hook(int fd, const __wasi_iovec_t *iovs, size_t iovcnt,
                         size_t *nread);
__WAFFLE_SLEEP_HOOK extern __wasi_errno_t
__waffle_sleep_poll_hook(const __wasi_subscription_t *in, __wasi_event_t *out,
                         size_t nsubscriptions, size_t *nevents,
                         const uint64_t *sigmask);
#undef __WAFFLE_SLEEP_HOOK
#endif

#endif
