#include <wasi/api.h>
#if !defined(__wasip1__)
#error "waffle-fs-hooks.c is only built for WASI preview 1"
#endif
#include <errno.h>
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <sys/statfs.h>
#include <sys/sysinfo.h>
#include <unistd.h>
// This object defines the profile hooks, so it declares them strong.
#define __WAFFLE_PROFILE_HOOKS_DEFINED
#include <wasi/waffle_cancel.h>
#include <wasi/waffle_exit_mask.h>
#include <wasi/waffle_fork.h>
#include <wasi/waffle_posix.h>

// The profile needs getcwd.o's resolver even when the program only calls
// open. Section collection drops this pointer after archive selection.
__attribute__((__visibility__("hidden"))) char *(*const __waffle_getcwd_link)(char *, size_t) = getcwd;

// The Waffle profile's hooks (wasi/waffle_posix.h) over runtime_fs. See
// docs/host-abi.md in the Waffle repository.

__attribute__((import_module("runtime_fs"), import_name("nprocessors"))) extern uint32_t
__waffle_runtime_fs_nprocessors(uint32_t *count);

__attribute__((import_module("runtime_fs"), import_name("uname_release"))) extern uint32_t
__waffle_runtime_fs_uname_release(char *buf, uint32_t capacity);

__attribute__((import_module("runtime_fs"), import_name("fd_statfs"))) extern uint32_t
__waffle_runtime_fs_fd_statfs(uint32_t fd, struct statfs *out, uint32_t out_len);

__attribute__((import_module("runtime_fs"), import_name("path_statfs"))) extern uint32_t
__waffle_runtime_fs_path_statfs(uint32_t fd, uint32_t flags, const char *path,
                                uint32_t path_len, struct statfs *out, uint32_t out_len);

__attribute__((import_module("runtime_fs"), import_name("sysinfo"))) extern uint32_t
__waffle_runtime_fs_sysinfo(struct sysinfo *out, uint32_t out_len);

__attribute__((import_module("runtime_fs"), import_name("umask"))) extern uint32_t
__waffle_runtime_fs_umask(uint32_t mask, uint32_t *previous);

__attribute__((import_module("runtime_fs"), import_name("path_open_mode"))) extern uint32_t
__waffle_runtime_fs_path_open_mode(uint32_t fd, uint32_t dirflags, const char *path,
                                   uint32_t path_len, uint32_t oflags,
                                   uint64_t fs_rights_base,
                                   uint64_t fs_rights_inheriting, uint32_t fdflags,
                                   uint32_t mode, __wasi_fd_t *opened);

__attribute__((import_module("runtime_fs"),
               import_name("path_create_directory_mode"))) extern uint32_t
__waffle_runtime_fs_path_create_directory_mode(uint32_t fd, const char *path,
                                               uint32_t path_len, uint32_t mode);

__attribute__((import_module("runtime_fs"), import_name("fd_filestat_ext"))) extern uint32_t
__waffle_runtime_fs_fd_filestat_ext(uint32_t fd, __waffle_filestat_ext_t *out, uint32_t out_len);

__attribute__((import_module("runtime_fs"), import_name("path_filestat_ext"))) extern uint32_t
__waffle_runtime_fs_path_filestat_ext(uint32_t fd, uint32_t flags, const char *path,
                                      uint32_t path_len, __waffle_filestat_ext_t *out,
                                      uint32_t out_len);

__attribute__((import_module("runtime_fs"), import_name("path_access"))) extern uint32_t
__waffle_runtime_fs_path_access(uint32_t fd, const char *path, uint32_t path_len, uint32_t amode,
                                uint32_t flags);

__attribute__((import_module("runtime_fs"), import_name("fd_filestat_set_mode"))) extern uint32_t
__waffle_runtime_fs_fd_filestat_set_mode(uint32_t fd, uint32_t mode);

__attribute__((import_module("runtime_fs"), import_name("path_filestat_set_mode"))) extern uint32_t
__waffle_runtime_fs_path_filestat_set_mode(uint32_t fd, const char *path, uint32_t path_len,
                                           uint32_t flags, uint32_t mode);

__attribute__((import_module("runtime_fs"), import_name("path_mkfifo"))) extern uint32_t
__waffle_runtime_fs_path_mkfifo(uint32_t fd, const char *path, uint32_t path_len, uint32_t mode);

__attribute__((import_module("runtime_fs"), import_name("path_truncate"))) extern uint32_t
__waffle_runtime_fs_path_truncate(uint32_t fd, const char *path, uint32_t path_len,
                                  uint64_t size);

__attribute__((import_module("runtime_fs"), import_name("cwd_route"))) extern int32_t
__waffle_runtime_fs_cwd_route(void);

__attribute__((import_module("runtime_fs"), import_name("chdir"))) extern uint32_t
__waffle_runtime_fs_chdir(const char *path, uint32_t path_len);

__attribute__((import_module("runtime_fs"), import_name("fchdir"))) extern uint32_t
__waffle_runtime_fs_fchdir(uint32_t fd);

__attribute__((import_module("runtime_fs"), import_name("getcwd"))) extern uint32_t
__waffle_runtime_fs_getcwd(char *buf, uint32_t capacity, uint32_t *used);

__attribute__((import_module("runtime_fs"), import_name("memfd_create"))) extern uint32_t
__waffle_runtime_fs_memfd_create(const char *name, uint32_t len, uint32_t flags, uint32_t *fd);

__attribute__((import_module("runtime_fs"), import_name("fd_get_seals"))) extern uint32_t
__waffle_runtime_fs_fd_get_seals(uint32_t fd, uint32_t *seals);

__attribute__((import_module("runtime_fs"), import_name("fd_add_seals"))) extern uint32_t
__waffle_runtime_fs_fd_add_seals(uint32_t fd, uint32_t seals);

__attribute__((import_module("runtime_fs"), import_name("mmap_shared_attach"))) extern uint32_t
__waffle_runtime_fs_mmap_shared_attach(uint32_t fd, void *addr, uint32_t length,
                                       uint64_t offset, uint32_t *id);

__attribute__((import_module("runtime_fs"), import_name("mmap_shared_detach"))) extern uint32_t
__waffle_runtime_fs_mmap_shared_detach(uint32_t id);

__attribute__((import_module("runtime_fs"), import_name("sync"))) extern uint32_t
__waffle_runtime_fs_sync(void);

__attribute__((import_module("runtime_fs"), import_name("sem_attach"))) extern uint32_t
__waffle_runtime_fs_sem_attach(uint32_t fd, uint32_t *id);

__attribute__((import_module("runtime_fs"), import_name("sem_detach"))) extern uint32_t
__waffle_runtime_fs_sem_detach(uint32_t id);

__attribute__((import_module("runtime_fs"), import_name("sem_wait"))) extern uint32_t
__waffle_runtime_fs_sem_wait(uint32_t id, uint32_t mode, int64_t deadline_ns);

__attribute__((import_module("runtime_fs"), import_name("sem_post"))) extern uint32_t
__waffle_runtime_fs_sem_post(uint32_t id);

__attribute__((import_module("runtime_fs"), import_name("sem_getvalue"))) extern uint32_t
__waffle_runtime_fs_sem_getvalue(uint32_t id, uint32_t *value);

_Static_assert(sizeof(__waffle_filestat_ext_t) == 96, "runtime_fs extended filestat is 96 bytes");

// The host's statfs record is musl's wasm32 struct statfs.
_Static_assert(sizeof(struct statfs) == 88, "runtime_fs statfs record is 88 bytes");
_Static_assert(offsetof(struct statfs, f_blocks) == 8, "f_blocks offset");
_Static_assert(offsetof(struct statfs, f_fsid) == 48, "f_fsid offset");
_Static_assert(offsetof(struct statfs, f_namelen) == 56, "f_namelen offset");
_Static_assert(offsetof(struct statfs, f_flags) == 64, "f_flags offset");
// The host's sysinfo record is Linux's 32-bit struct sysinfo, which musl's
// struct begins with; musl adds reserved bytes after mem_unit.
_Static_assert(offsetof(struct sysinfo, totalram) == 16, "totalram offset");
_Static_assert(offsetof(struct sysinfo, procs) == 40, "procs offset");
_Static_assert(offsetof(struct sysinfo, mem_unit) == 52, "mem_unit offset");
_Static_assert(sizeof(struct sysinfo) >= __WAFFLE_SYSINFO_RECORD_SIZE,
               "struct sysinfo holds the runtime_fs record");

__wasi_eventtype_t __waffle_poll_fd_state_hook(void) { return __WAFFLE_EVENTTYPE_FD_STATE; }

__wasi_errno_t __waffle_umask_hook(uint32_t mask, uint32_t *previous) {
  return (__wasi_errno_t)__waffle_runtime_fs_umask(mask, previous);
}

__wasi_errno_t __waffle_nprocessors_hook(uint32_t *count) {
  return (__wasi_errno_t)__waffle_runtime_fs_nprocessors(count);
}

__wasi_errno_t __waffle_uname_release_hook(char *buf, uint32_t capacity) {
  return (__wasi_errno_t)__waffle_runtime_fs_uname_release(buf, capacity);
}

__wasi_errno_t __waffle_fd_statfs_hook(__wasi_fd_t fd, struct statfs *out) {
  return (__wasi_errno_t)__waffle_runtime_fs_fd_statfs(fd, out, (uint32_t)sizeof(*out));
}

__wasi_errno_t __waffle_path_statfs_hook(__wasi_fd_t fd, __wasi_lookupflags_t flags,
                                         const char *path, struct statfs *out) {
  return (__wasi_errno_t)__waffle_runtime_fs_path_statfs(
      fd, flags, path, (uint32_t)strlen(path), out, (uint32_t)sizeof(*out));
}

__wasi_errno_t __waffle_sysinfo_hook(struct sysinfo *out) {
  return (__wasi_errno_t)__waffle_runtime_fs_sysinfo(out, __WAFFLE_SYSINFO_RECORD_SIZE);
}

__wasi_errno_t __waffle_path_open_hook(__wasi_fd_t fd, __wasi_lookupflags_t dirflags,
                                       const char *path, __wasi_oflags_t oflags,
                                       __wasi_rights_t fs_rights_base,
                                       __wasi_rights_t fs_rights_inheriting,
                                       __wasi_fdflags_t fdflags, uint32_t mode,
                                       __wasi_fd_t *opened) {
  // The block of the open and openat cancellation points
  // (wasi/waffle_cancel.h).
  uint32_t path_len = (uint32_t)strlen(path);
  return (__wasi_errno_t)WAFFLE_CANCEL_WINDOW(
      __WASI_ERRNO_INTR,
      __waffle_runtime_fs_path_open_mode(fd, dirflags, path, path_len, oflags,
                                         fs_rights_base, fs_rights_inheriting,
                                         fdflags, mode, opened));
}

__wasi_errno_t __waffle_path_create_directory_hook(__wasi_fd_t fd, const char *path,
                                                   uint32_t mode) {
  return (__wasi_errno_t)__waffle_runtime_fs_path_create_directory_mode(
      fd, path, (uint32_t)strlen(path), mode);
}

__wasi_errno_t __waffle_fd_filestat_get_hook(__wasi_fd_t fd, __waffle_filestat_ext_t *out) {
  return (__wasi_errno_t)__waffle_runtime_fs_fd_filestat_ext(fd, out, (uint32_t)sizeof(*out));
}

__wasi_errno_t __waffle_path_filestat_get_hook(__wasi_fd_t fd, __wasi_lookupflags_t flags,
                                               const char *path,
                                               __waffle_filestat_ext_t *out) {
  return (__wasi_errno_t)__waffle_runtime_fs_path_filestat_ext(
      fd, flags, path, (uint32_t)strlen(path), out, (uint32_t)sizeof(*out));
}

__wasi_errno_t __waffle_fd_filestat_set_mode_hook(__wasi_fd_t fd, uint32_t mode) {
  return (__wasi_errno_t)__waffle_runtime_fs_fd_filestat_set_mode(fd, mode);
}

__wasi_errno_t __waffle_path_filestat_set_mode_hook(__wasi_fd_t fd, __wasi_lookupflags_t flags,
                                                    const char *path, uint32_t mode) {
  return (__wasi_errno_t)__waffle_runtime_fs_path_filestat_set_mode(
      fd, path, (uint32_t)strlen(path), flags, mode);
}

__wasi_errno_t __waffle_path_access_hook(__wasi_fd_t fd, const char *path, uint32_t amode,
                                         __wasi_lookupflags_t flags) {
  return (__wasi_errno_t)__waffle_runtime_fs_path_access(
      fd, path, (uint32_t)strlen(path), amode, flags);
}

__wasi_errno_t __waffle_path_mkfifo_hook(__wasi_fd_t fd, const char *path, uint32_t mode) {
  return (__wasi_errno_t)__waffle_runtime_fs_path_mkfifo(fd, path, (uint32_t)strlen(path), mode);
}

__wasi_errno_t __waffle_path_truncate_hook(__wasi_fd_t fd, const char *path,
                                           __wasi_filesize_t size) {
  return (__wasi_errno_t)__waffle_runtime_fs_path_truncate(fd, path, (uint32_t)strlen(path), size);
}

int32_t __waffle_cwd_route_hook(void) {
  return __waffle_runtime_fs_cwd_route();
}

__wasi_errno_t __waffle_chdir_hook(const char *path) {
  return (__wasi_errno_t)__waffle_runtime_fs_chdir(path, (uint32_t)strlen(path));
}

__wasi_errno_t __waffle_fchdir_hook(__wasi_fd_t fd) {
  return (__wasi_errno_t)__waffle_runtime_fs_fchdir(fd);
}

__wasi_errno_t __waffle_getcwd_hook(char *buf, uint32_t capacity, uint32_t *used) {
  return (__wasi_errno_t)__waffle_runtime_fs_getcwd(buf, capacity, used);
}

__wasi_errno_t __waffle_memfd_create_hook(const char *name, uint32_t len,
                                          uint32_t flags, uint32_t *fd) {
  return (__wasi_errno_t)__waffle_runtime_fs_memfd_create(name, len, flags, fd);
}

__wasi_errno_t __waffle_fd_get_seals_hook(uint32_t fd, uint32_t *seals) {
  return (__wasi_errno_t)__waffle_runtime_fs_fd_get_seals(fd, seals);
}

__wasi_errno_t __waffle_fd_add_seals_hook(uint32_t fd, uint32_t seals) {
  return (__wasi_errno_t)__waffle_runtime_fs_fd_add_seals(fd, seals);
}

__wasi_errno_t __waffle_mmap_shared_attach_hook(uint32_t fd, void *addr, uint32_t length,
                                                uint64_t offset, uint32_t *id) {
  return (__wasi_errno_t)__waffle_runtime_fs_mmap_shared_attach(fd, addr, length, offset, id);
}

__wasi_errno_t __waffle_mmap_shared_detach_hook(uint32_t id) {
  return (__wasi_errno_t)__waffle_runtime_fs_mmap_shared_detach(id);
}

__wasi_errno_t __waffle_sync_hook(void) {
  return (__wasi_errno_t)__waffle_runtime_fs_sync();
}

__wasi_errno_t __waffle_sem_attach_hook(__wasi_fd_t fd, uint32_t *id) {
  return (__wasi_errno_t)__waffle_runtime_fs_sem_attach(fd, id);
}

__wasi_errno_t __waffle_sem_detach_hook(uint32_t id) {
  return (__wasi_errno_t)__waffle_runtime_fs_sem_detach(id);
}

__wasi_errno_t __waffle_sem_wait_hook(uint32_t id, uint32_t mode, int64_t deadline_ns) {
  // The block of sem_wait and sem_timedwait on a named semaphore
  // (wasi/waffle_cancel.h). sem_trywait is no point, so its test is false.
  return (__wasi_errno_t)WAFFLE_CANCEL_WINDOW(
      __WASI_ERRNO_INTR, __waffle_runtime_fs_sem_wait(id, mode, deadline_ns));
}

__wasi_errno_t __waffle_sem_post_hook(uint32_t id) {
  return (__wasi_errno_t)__waffle_runtime_fs_sem_post(id);
}

__wasi_errno_t __waffle_sem_getvalue_hook(uint32_t id, uint32_t *value) {
  return (__wasi_errno_t)__waffle_runtime_fs_sem_getvalue(id, value);
}

// Keep the signal dependency after the filesystem imports. Pulling pause's
// archive member earlier reorders runtime_proc.signal even for commands
// that never reach select.
int __waffle_select_pause_hook(void) { return pause(); }

__attribute__((import_module("runtime_proc"), import_name("ppoll"))) extern int32_t
__waffle_rp_ppoll(const __wasi_subscription_t *subscriptions, __wasi_event_t *events,
                  uint32_t nsubscriptions, __wasi_size_t *nevents, const uint64_t *sigmask);

__wasi_errno_t __waffle_ppoll_hook(const __wasi_subscription_t *subscriptions,
                                   __wasi_event_t *events, __wasi_size_t nsubscriptions,
                                   __wasi_size_t *nevents, const uint64_t *sigmask) {
  int32_t rc = WAFFLE_CANCEL_WINDOW(
      -EINTR, __waffle_rp_ppoll(subscriptions, events, nsubscriptions, nevents, sigmask));
  if (rc <= 0) return (__wasi_errno_t)-rc;
  // A fork child's exec or exit landed the parent here.
  if (__waffle_fork_longjmp) __waffle_fork_longjmp();
  return __WASI_ERRNO_NOSYS;
}

#ifdef __wasm_atomics__
void __waffle_block_exit_hook(void) { __waffle_block_application_signals(); }
#endif
