#ifndef __wasi_waffle_posix_h
#define __wasi_waffle_posix_h

// Waffle's POSIX file modes, ownership and umask. See docs/wasi-libc.md in the
// Waffle repository.

#include <__typedef_clockid_t.h>
#include <__typedef_sigset_t.h>
#include <stdbool.h>
#include <stdint.h>
#include <sys/types.h>
#include <wasi/api.h>

// The single guest principal that getuid and getpwuid report.
#define __WAFFLE_PRINCIPAL_UID 1000
#define __WAFFLE_PRINCIPAL_GID 1000
#define __WAFFLE_PRINCIPAL_NAME "user"

// runtime_fs's extended filestat: the Preview 1 record, then the inode's mode,
// owner, 512-byte block count, and device number when the flags say the host
// reports them. Preview 1 has no FIFO filetype, so the FIFO flag names one.
// rdev is a character device's number in musl's dev_t encoding (makedev).
typedef struct __waffle_filestat_ext {
  __wasi_filestat_t stat;
  uint32_t flags;
  uint32_t mode;
  uint32_t uid;
  uint32_t gid;
  uint64_t blocks;
  uint64_t rdev;
} __waffle_filestat_ext_t;
#define __WAFFLE_FILESTAT_EXT_MODE 1u
#define __WAFFLE_FILESTAT_EXT_OWNER 2u
#define __WAFFLE_FILESTAT_EXT_BLOCKS 4u
#define __WAFFLE_FILESTAT_EXT_FIFO 8u
#define __WAFFLE_FILESTAT_EXT_RDEV 16u
#define __WAFFLE_OFLAGS_NOCTTY 16u
// path_open_mode's oflags bit for an open that asked for write access
// (O_WRONLY or O_RDWR). Preview 1 rights say what a descriptor may do, not how
// it was opened, so this is how the host learns to refuse a directory, as
// Linux's may_open does, with EISDIR.
#define __WAFFLE_OFLAGS_WRITE 32u
// Install the descriptor with FD_CLOEXEC in the same operation as open.
#define __WAFFLE_OFLAGS_CLOEXEC 64u
// Open a path-only descriptor (Linux's O_PATH): the host resolves the name and
// opens no driver. It ignores every other private bit except close-on-exec.
#define __WAFFLE_OFLAGS_PATH 128u

// Waffle's poll_oneoff reports each descriptor's state as Linux's poll computes
// it, in an fd event's eventrwflags above Preview 1's HANGUP bit. REVENTS marks
// an event that carries the state, and the other bits are Linux's POLLIN,
// POLLOUT, POLLERR, POLLHUP and POLLNVAL shifted left by 8. Waffle marks every
// fd event; Preview 1 defines only bit 0, so a stock host marks none.
#define __WAFFLE_EVENTRWFLAGS_IN ((__wasi_eventrwflags_t)0x0100)
#define __WAFFLE_EVENTRWFLAGS_OUT ((__wasi_eventrwflags_t)0x0400)
#define __WAFFLE_EVENTRWFLAGS_ERR ((__wasi_eventrwflags_t)0x0800)
#define __WAFFLE_EVENTRWFLAGS_HUP ((__wasi_eventrwflags_t)0x1000)
#define __WAFFLE_EVENTRWFLAGS_NVAL ((__wasi_eventrwflags_t)0x2000)
#define __WAFFLE_EVENTRWFLAGS_RDHUP ((__wasi_eventrwflags_t)0x4000)
#define __WAFFLE_EVENTRWFLAGS_REVENTS ((__wasi_eventrwflags_t)0x8000)
// Waffle's poll_oneoff subscription to a descriptor's state alone, laid out as
// FD_READ's: it fires only on an error, a hangup or a closed descriptor, as
// Linux's poll watches a pollfd whose events are 0. Preview 1 defines tags 0
// to 2, so a stock host refuses it with EINVAL.
#define __WAFFLE_EVENTTYPE_FD_STATE ((__wasi_eventtype_t)3)
// Waffle's poll_oneoff subscription to POLLRDHUP without POLLIN, laid out as
// FD_READ's: it fires on peer half-close (POLLRDHUP) or unmaskable state bits.
#define __WAFFLE_EVENTTYPE_FD_RDHUP ((__wasi_eventtype_t)4)

// The Waffle profile's hooks. waffle-fs-hooks.c defines each over a
// runtime_fs import; a plain link leaves them null and imports nothing new.
// Filesystem operations return a WASI errno. The cwd, open, truncate, memfd
// and seal hooks' answers are final, ENOSYS included.
// For the others, ENOSYS means the host has no such support, and the
// caller falls back to plain Preview 1. For system information that means
// one CPU and release "0.0.0", just as when the profile is absent. For mmap
// it means that nothing can be shared.
#ifdef __WAFFLE_PROFILE_HOOKS_DEFINED
#define __WAFFLE_HOOK
#else
#define __WAFFLE_HOOK __attribute__((__weak__))
#endif
// Without these hooks, memfd_create fails with ENOSYS, seal operations
// with EINVAL, and writable shared mappings of a file with ENOTSUP. Other
// shared mappings get memory of their own.
__WAFFLE_HOOK extern __wasi_errno_t
__waffle_memfd_create_hook(const char *name, uint32_t len, uint32_t flags,
                           uint32_t *fd);
__WAFFLE_HOOK extern __wasi_errno_t
__waffle_fd_get_seals_hook(uint32_t fd, uint32_t *seals);
__WAFFLE_HOOK extern __wasi_errno_t
__waffle_fd_add_seals_hook(uint32_t fd, uint32_t seals);

// runtime_fs.mmap_shared. A zero capacity queries the whole allocation.
// Only the returned base and shadow belong to the committed mapping.
enum {
  __WAFFLE_MAP = 1,
  __WAFFLE_REMAP = 2,
  __WAFFLE_PROTECT = 3,
  __WAFFLE_UNMAP = 4,
  __WAFFLE_SYNC = 5,
};

typedef struct {
  uint32_t bytes;
  uint32_t bias;
  void *base;
  void *shadow;
  uint32_t released;
} __waffle_mapping_t;

__WAFFLE_HOOK extern __wasi_errno_t
__waffle_mmap_shared_hook(uint32_t op, int fd, int64_t offset, uint32_t length,
                          uint32_t prot, void *old, uint32_t old_length,
                          void *copy, void *twin, uint32_t capacity,
                          __waffle_mapping_t *out);

// Named semaphores over runtime_fs's counting imports. Without these hooks,
// sem_open fails with ENOSYS.
enum {
  __WAFFLE_SEM_WAIT_TRY = 0,
  __WAFFLE_SEM_WAIT_BLOCK = 1,
  __WAFFLE_SEM_WAIT_UNTIL = 2,
};
__WAFFLE_HOOK extern __wasi_errno_t __waffle_sem_attach_hook(__wasi_fd_t fd,
                                                             uint32_t *id);
__WAFFLE_HOOK extern __wasi_errno_t __waffle_sem_detach_hook(uint32_t id);
// mode is a __WAFFLE_SEM_WAIT_* value; deadline_ns is on CLOCK_REALTIME and
// only __WAFFLE_SEM_WAIT_UNTIL reads it.
__WAFFLE_HOOK extern __wasi_errno_t
__waffle_sem_wait_hook(uint32_t id, uint32_t mode, int64_t deadline_ns);
__WAFFLE_HOOK extern __wasi_errno_t __waffle_sem_post_hook(uint32_t id);
__WAFFLE_HOOK extern __wasi_errno_t __waffle_sem_getvalue_hook(uint32_t id,
                                                               uint32_t *value);

__WAFFLE_HOOK extern __wasi_errno_t
__waffle_umask_hook(uint32_t mask, uint32_t *previous);
__WAFFLE_HOOK extern __wasi_errno_t __waffle_nprocessors_hook(uint32_t *count);
__WAFFLE_HOOK extern __wasi_errno_t
__waffle_uname_release_hook(char *buf, uint32_t capacity);

// Filesystem and system statistics. The host writes musl's wasm32 struct
// statfs and the first __WAFFLE_SYSINFO_RECORD_SIZE bytes of struct sysinfo,
// Linux's 32-bit record, and writes nothing on an error. ENOSYS is final: the
// callers have no Preview 1 fallback.
#define __WAFFLE_SYSINFO_RECORD_SIZE 64u
struct statfs;
struct sysinfo;
__WAFFLE_HOOK extern __wasi_errno_t
__waffle_fd_statfs_hook(__wasi_fd_t fd, struct statfs *out);
__WAFFLE_HOOK extern __wasi_errno_t
__waffle_path_statfs_hook(__wasi_fd_t fd, __wasi_lookupflags_t flags,
                          const char *path, struct statfs *out);
__WAFFLE_HOOK extern __wasi_errno_t __waffle_sysinfo_hook(struct sysinfo *out);
__WAFFLE_HOOK extern __wasi_errno_t __waffle_path_open_hook(
    __wasi_fd_t fd, __wasi_lookupflags_t dirflags, const char *path,
    __wasi_oflags_t oflags, __wasi_rights_t fs_rights_base,
    __wasi_rights_t fs_rights_inheriting, __wasi_fdflags_t fdflags,
    uint32_t mode, __wasi_fd_t *opened);
__WAFFLE_HOOK extern __wasi_errno_t
__waffle_path_create_directory_hook(__wasi_fd_t fd, const char *path,
                                    uint32_t mode);
__WAFFLE_HOOK extern __wasi_errno_t
__waffle_fd_filestat_get_hook(__wasi_fd_t fd, __waffle_filestat_ext_t *out);
__WAFFLE_HOOK extern __wasi_errno_t
__waffle_path_filestat_get_hook(__wasi_fd_t fd, __wasi_lookupflags_t flags,
                                const char *path, __waffle_filestat_ext_t *out);
__WAFFLE_HOOK extern __wasi_errno_t
__waffle_fd_filestat_set_mode_hook(__wasi_fd_t fd, uint32_t mode);
__WAFFLE_HOOK extern __wasi_errno_t
__waffle_path_filestat_set_mode_hook(__wasi_fd_t fd, __wasi_lookupflags_t flags,
                                     const char *path, uint32_t mode);
__WAFFLE_HOOK extern __wasi_errno_t
__waffle_path_access_hook(__wasi_fd_t fd, const char *path, uint32_t amode,
                          __wasi_lookupflags_t flags);
__WAFFLE_HOOK extern __wasi_errno_t
__waffle_path_mkfifo_hook(__wasi_fd_t fd, const char *path, uint32_t mode);
__WAFFLE_HOOK extern __wasi_errno_t
__waffle_path_truncate_hook(__wasi_fd_t fd, const char *path,
                            __wasi_filesize_t size);
__WAFFLE_HOOK extern __wasi_errno_t
__waffle_getcwd_hook(char *buf, uint32_t capacity, uint32_t *used);

#ifndef __WAFFLE_PROFILE_HOOKS_DEFINED
// Whether the kernel resolves absolute paths and those relative to the working
// directory. It does so for every program with these hooks. A plain link keeps
// the working directory in libc and resolves both against its preopens.
static inline bool __waffle_kernel_cwd(void) {
  return __waffle_getcwd_hook != 0;
}
#endif

__WAFFLE_HOOK extern __wasi_errno_t __waffle_sync_hook(void);

// These local profile hooks have no runtime_fs import. A plain link leaves
// them null. Poll gets the FD_STATE tag and select uses pause() to wait for
// a signal when it has neither a direction to watch nor a timeout.
__WAFFLE_HOOK extern __wasi_eventtype_t __waffle_poll_fd_state_hook(void);
__WAFFLE_HOOK extern int __waffle_select_pause_hook(void);
// poll_oneoff under a temporary signal mask, over runtime_proc.ppoll. It is
// the block of ppoll's and pselect's cancellation point.
__WAFFLE_HOOK extern __wasi_errno_t
__waffle_ppoll_hook(const __wasi_subscription_t *subscriptions,
                    __wasi_event_t *events, __wasi_size_t nsubscriptions,
                    __wasi_size_t *nevents, const uint64_t *sigmask);
// Blocks every application signal on an exiting main thread in a program that
// calls ppoll or pselect (wasi/waffle_exit_mask.h).
__WAFFLE_HOOK extern void __waffle_block_exit_hook(void);

int __waffle_chmod(const char *path, mode_t mode, int flag);
int __waffle_nocwd_fchmodat(int dirfd, const char *path, mode_t mode, int flag);
int __waffle_nocwd_openat_mode(int dirfd, const char *path, int oflag,
                               mode_t mode);
int __waffle_nocwd_mkdirat_mode(int dirfd, const char *path, mode_t mode);
int __waffle_nocwd_mkfifoat(int dirfd, const char *path, mode_t mode);
// truncate's route through the path-truncate hook: 0, or -1 with the host's
// errno, which is final; 1 only when no hook is linked.
int __waffle_truncate(const char *path, off_t length);

struct itimerspec;

struct __waffle_raw_timespec {
  int64_t tv_sec;
  int32_t tv_nsec;
  int32_t _pad;
};
_Static_assert(sizeof(struct __waffle_raw_timespec) == 16,
               "__waffle_raw_timespec must be 16 bytes");

struct __waffle_raw_itimerspec {
  struct __waffle_raw_timespec it_interval;
  struct __waffle_raw_timespec it_value;
};
_Static_assert(sizeof(struct __waffle_raw_itimerspec) == 32,
               "__waffle_raw_itimerspec must be 32 bytes");

__attribute__((__visibility__("hidden"))) uint64_t
__waffle_pack_sigset(const sigset_t *set);
__attribute__((__visibility__("hidden"))) int
__waffle_decode_clock_id(clockid_t clock_id, int32_t *out);
__attribute__((__visibility__("hidden"))) void
__waffle_pack_itimerspec(const struct itimerspec *src,
                         struct __waffle_raw_itimerspec *dst);
__attribute__((__visibility__("hidden"))) void
__waffle_unpack_itimerspec(const struct __waffle_raw_itimerspec *src,
                           struct itimerspec *dst);

#endif
