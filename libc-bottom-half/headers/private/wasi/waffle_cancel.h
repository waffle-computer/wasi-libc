#ifndef __wasi_waffle_cancel_h
#define __wasi_waffle_cancel_h

// Deferred cancellation at host-wait cancellation points.
//
// pthread_cancel stores the request in the target's descriptor and sends it
// SIGCANCEL. libc's dispatcher answers SIGCANCEL with "ran, no restart" only
// while the thread is inside a point (its marker is set) with a cancel
// pending and not disabled, so the point's block returns EINTR. Otherwise the
// answer is "no handler" and the block restarts invisibly. Every point keeps
// four rules:
//
//   1. Marker. __waffle_cancel_point_enter sets the marker before the entry
//      test, and __waffle_cancel_point_leave restores it once the block has
//      returned. A socket wait keeps it through its signal-critical exit,
//      whose dispatch decides the interruption.
//   2. Window. WAFFLE_CANCEL_WINDOW puts the entry test directly before the
//      block: no call to a defined function, no loop and no other import in
//      between, so no interrupt checkpoint can claim SIGCANCEL after the test.
//      Arguments are computed and allocations made before it.
//   3. Acting is last. Only the outermost point acts, in
//      __waffle_cancel_point_leave, after it has left its signal-critical
//      sections and released its allocations. A point nested in another
//      returns EINTR to it instead.
//   4. A committed result never cancels: only EINTR acts. A cancel that
//      arrives after the block committed acts at the next point.
//
// The hooks are defined in pthread_cancel.o on wasm32-wasip1-threads, so a
// program that never links pthread_cancel leaves them undefined and every
// point reduces to its block. On wasm32-wasip1 they do not exist.

#include <errno.h>
#include <stdint.h>
#include <sys/types.h>
#include <wasi/version.h>

struct iovec;

#ifdef __wasi_pthread_exit__
// pthread_cancel.c defines the hooks and includes this header with
// __WAFFLE_CANCEL_HOOKS_DEFINED, so its definitions stay strong.
#ifdef __WAFFLE_CANCEL_HOOKS_DEFINED
#define __WAFFLE_CANCEL_HOOK __attribute__((__visibility__("hidden")))
#else
#define __WAFFLE_CANCEL_HOOK __attribute__((__weak__, __visibility__("hidden")))
#endif
// Sets the calling thread's marker and returns the previous one. The
// dispatcher clears it around an application handler with marker 0.
__WAFFLE_CANCEL_HOOK int __waffle_cancel_mark(int marker);
// True inside a point with a cancel pending and not disabled.
__WAFFLE_CANCEL_HOOK int __waffle_cancel_requested(void);
// Restores the marker to `outer`. An outermost point whose block returned
// EINTR with a cancel pending acts: enabled cancellation exits the thread with
// PTHREAD_CANCELED, and masked cancellation (pthread_cond_wait's) disables it
// and returns ECANCELED. Every other error is returned unchanged.
__WAFFLE_CANCEL_HOOK int __waffle_cancel_leave(int outer, int error);
// musl's entry test: acts when a cancel is pending and enabled.
__WAFFLE_CANCEL_HOOK void __testcancel(void);
#undef __WAFFLE_CANCEL_HOOK

static inline int __waffle_cancel_swap_marker(int marker) {
  return &__waffle_cancel_mark ? __waffle_cancel_mark(marker) : 0;
}

static inline int __waffle_cancel_interrupts(void) {
  return &__waffle_cancel_requested && __waffle_cancel_requested();
}

static inline int __waffle_cancel_point_enter(void) {
  return __waffle_cancel_swap_marker(1);
}

static inline int __waffle_cancel_point_leave(int outer, int error) {
  return &__waffle_cancel_leave ? __waffle_cancel_leave(outer, error) : error;
}

// __waffle_cancel_point_leave for a call that reports failure as -1 and errno.
static inline long __waffle_cancel_point_finish(int outer, long result) {
  if (!&__waffle_cancel_leave)
    return result;
  int error = result < 0 ? errno : 0;
  int reported = __waffle_cancel_leave(outer, error);
  if (reported != error)
    errno = reported;
  return result;
}

// The entry-test-only points: close, fsync, fdatasync and msync.
static inline void __waffle_cancel_test_entry(void) {
  if (&__testcancel)
    __testcancel();
}

// Evaluates to `interrupted` when the entry test finds a cancel to act on,
// and otherwise to `block`, the point's one blocking import.
#define WAFFLE_CANCEL_WINDOW(interrupted, block)                               \
  (__waffle_cancel_interrupts() ? (interrupted) : (block))
#else
static inline int __waffle_cancel_swap_marker(int marker) {
  (void)marker;
  return 0;
}

static inline int __waffle_cancel_interrupts(void) { return 0; }

static inline int __waffle_cancel_point_enter(void) { return 0; }

static inline int __waffle_cancel_point_leave(int outer, int error) {
  (void)outer;
  return error;
}

static inline long __waffle_cancel_point_finish(int outer, long result) {
  (void)outer;
  return result;
}

static inline void __waffle_cancel_test_entry(void) {}

#define WAFFLE_CANCEL_WINDOW(interrupted, block) (block)
#endif

// libc's own calls inside functions that are not cancellation points, such as
// stdio, tmpfile, getaddrinfo, mknod, truncate, closedir and mmap. Each is its
// point's work without the point, as musl's raw syscalls are, so a descriptor
// or lock libc holds is never left behind by a cancel.
#define __WAFFLE_NOCANCEL __attribute__((__visibility__("hidden")))
__WAFFLE_NOCANCEL int __open_nocancel(const char *path, int oflag, mode_t mode);
__WAFFLE_NOCANCEL ssize_t __read_nocancel(int fd, void *buf, size_t nbyte);
__WAFFLE_NOCANCEL ssize_t __readv_nocancel(int fd, const struct iovec *iov,
                                           int iovcnt);
__WAFFLE_NOCANCEL ssize_t __writev_nocancel(int fd, const struct iovec *iov,
                                            int iovcnt);
// mmap in libwasi-emulated-mman.so reads private snapshots and closes its
// anonymous file without introducing a cancellation point. Export both from
// libc.so. The caller of __pread_nocancel has ruled out negative offsets.
#ifdef __PIC__
#define __WAFFLE_MMAN_CALL __attribute__((__visibility__("default")))
#else
#define __WAFFLE_MMAN_CALL __WAFFLE_NOCANCEL
#endif
__WAFFLE_MMAN_CALL ssize_t __pread_nocancel(int fd, void *buf, size_t nbyte,
                                            off_t offset);
__WAFFLE_MMAN_CALL int __close_nocancel(int fd);
#undef __WAFFLE_MMAN_CALL
// pclose's wait. waffle-process.o defines it, so libc.a reaches it weakly.
__WAFFLE_NOCANCEL pid_t __waitpid_nocancel(pid_t pid, int *status,
                                           int options);
#undef __WAFFLE_NOCANCEL

// The preview 1 imports behind point blocks. A point calls them directly:
// libc's __wasi_* wrappers are defined functions, whose entry would put an
// interrupt checkpoint inside the window.
#define WAFFLE_CANCEL_WASI_IMPORT(name)                                        \
  __attribute__((__import_module__("wasi_snapshot_preview1"),                  \
                 __import_name__(#name)))

WAFFLE_CANCEL_WASI_IMPORT(fd_read)
int32_t __imported_wasi_snapshot_preview1_fd_read(int32_t, int32_t, int32_t,
                                                  int32_t);
WAFFLE_CANCEL_WASI_IMPORT(fd_write)
int32_t __imported_wasi_snapshot_preview1_fd_write(int32_t, int32_t, int32_t,
                                                   int32_t);
WAFFLE_CANCEL_WASI_IMPORT(fd_pread)
int32_t __imported_wasi_snapshot_preview1_fd_pread(int32_t, int32_t, int32_t,
                                                   int64_t, int32_t);
WAFFLE_CANCEL_WASI_IMPORT(fd_pwrite)
int32_t __imported_wasi_snapshot_preview1_fd_pwrite(int32_t, int32_t, int32_t,
                                                    int64_t, int32_t);
WAFFLE_CANCEL_WASI_IMPORT(path_open)
int32_t __imported_wasi_snapshot_preview1_path_open(int32_t, int32_t, int32_t,
                                                    int32_t, int32_t, int64_t,
                                                    int64_t, int32_t, int32_t);
WAFFLE_CANCEL_WASI_IMPORT(poll_oneoff)
int32_t __imported_wasi_snapshot_preview1_poll_oneoff(int32_t, int32_t, int32_t,
                                                      int32_t);

#undef WAFFLE_CANCEL_WASI_IMPORT

#endif
