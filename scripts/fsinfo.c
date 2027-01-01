// Filesystem and system information. A stock link has no statfs or sysinfo
// host and fails with ENOSYS; mount fails with EPERM everywhere and the utmp
// database is empty. With -DRECORD_FSINFO the guest supplies the profile's
// hooks and checks what libc asks for and derives from their records. Run it
// with a directory preopened at /w.
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <linux/magic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/statfs.h>
#include <sys/statvfs.h>
#include <sys/sysinfo.h>
#include <sys/vfs.h>
#include <unistd.h>
#include <utmp.h>
#include <utmpx.h>

static void check(int ok, const char *what) {
  if (ok) return;
  fprintf(stderr, "FAIL fsinfo: %s\n", what);
  exit(1);
}

static void expect_error(int result, int error, const char *what) {
  check(result == -1 && errno == error, what);
}

static void check_mount(void) {
  _Static_assert(MS_RDONLY == 1 && MS_BIND == 4096 && MS_REC == 16384, "MS_*");
  _Static_assert(MNT_FORCE == 1 && MNT_DETACH == 2 && UMOUNT_NOFOLLOW == 8, "umount flags");
  expect_error(mount("none", "/w", "tmpfs", MS_RDONLY, NULL), EPERM, "mount");
  expect_error(umount("/w"), EPERM, "umount");
  expect_error(umount2("/w", MNT_DETACH), EPERM, "umount2");
}

static void check_utmp(void) {
  struct utmp line = {.ut_type = USER_PROCESS};
  setutent();
  check(getutent() == NULL, "getutent");
  check(getutid(&line) == NULL && getutline(&line) == NULL, "getutid, getutline");
  check(pututline(&line) == NULL, "pututline");
  endutent();
  setutxent();
  check(getutxent() == NULL && pututxline(&line) == NULL, "utmpx");
  endutxent();
  updwtmp(_PATH_WTMP, &line);
  expect_error(utmpname(_PATH_UTMP), ENOTSUP, "utmpname");
}

static void check_load_error(int error) {
  double values[] = {-1, -2, -3};
  expect_error(getloadavg(values, 3), error, "getloadavg error");
  check(values[0] == -1 && values[1] == -2 && values[2] == -3, "error changed loads");
}

#ifdef RECORD_FSINFO
#define __WAFFLE_PROFILE_HOOKS_DEFINED
#include <wasi/waffle_posix.h>

enum {
  RECORD_BLOCK = 4096,
  RECORD_BLOCKS = 128,
  RECORD_FREE = 96,
  RECORD_AVAILABLE = 64,
  RECORD_FILES = 1000,
  RECORD_FREE_FILES = 900,
  RECORD_FSID_LOW = 0x2a,
  RECORD_FSID_HIGH = 7,
  RECORD_NAME_MAX = 255,
  // Linux's ST_VALID, which statfs sets and musl's statvfs passes on.
  STATFS_VALID = 0x20,
  RECORD_FLAGS = STATFS_VALID | ST_RDONLY,
  RECORD_UPTIME = 42,
  LOAD_UNIT = 1 << SI_LOAD_SHIFT,
  RECORD_LOAD = 3 * LOAD_UNIT + LOAD_UNIT / 2,
  RECORD_RAM = 1024,
  RECORD_FREE_RAM = 512,
  RECORD_PROCS = 5,
  RECORD_MEM_UNIT = 4096,
  RESERVED_BYTE = 0x5a,
};

static __wasi_errno_t failure;
static unsigned path_calls, fd_calls, info_calls;

static void fill_statfs(struct statfs *out) {
  memset(out, 0, sizeof *out);
  out->f_type = TMPFS_MAGIC;
  out->f_bsize = RECORD_BLOCK;
  out->f_blocks = RECORD_BLOCKS;
  out->f_bfree = RECORD_FREE;
  out->f_bavail = RECORD_AVAILABLE;
  out->f_files = RECORD_FILES;
  out->f_ffree = RECORD_FREE_FILES;
  out->f_fsid.__val[0] = RECORD_FSID_LOW;
  out->f_fsid.__val[1] = RECORD_FSID_HIGH;
  out->f_namelen = RECORD_NAME_MAX;
  out->f_flags = RECORD_FLAGS;
}

__wasi_errno_t __waffle_path_statfs_hook(__wasi_fd_t fd, __wasi_lookupflags_t flags,
                                         const char *path, struct statfs *out) {
  path_calls++;
  (void)fd;
  check(flags == __WASI_LOOKUPFLAGS_SYMLINK_FOLLOW, "statfs follows the final link");
  check(!strcmp(path, "sub"), "statfs path relative to the preopen");
  if (!failure) fill_statfs(out);
  return failure;
}

__wasi_errno_t __waffle_fd_statfs_hook(__wasi_fd_t fd, struct statfs *out) {
  fd_calls++;
  check(fd == STDOUT_FILENO, "fstatfs descriptor");
  if (!failure) fill_statfs(out);
  return failure;
}

// The host writes only Linux's 64-byte record; the rest of musl's struct is
// reserved and must reach the caller as zeros.
__wasi_errno_t __waffle_sysinfo_hook(struct sysinfo *out) {
  info_calls++;
  if (failure) return failure;
  out->uptime = RECORD_UPTIME;
  out->loads[0] = RECORD_LOAD;
  out->loads[1] = LOAD_UNIT / 4;
  out->loads[2] = 7 * LOAD_UNIT + LOAD_UNIT / 8;
  out->totalram = RECORD_RAM;
  out->freeram = RECORD_FREE_RAM;
  out->procs = RECORD_PROCS;
  out->mem_unit = RECORD_MEM_UNIT;
  return 0;
}

static void expect_statfs(const struct statfs *fs) {
  check(fs->f_type == TMPFS_MAGIC && fs->f_bsize == RECORD_BLOCK, "statfs type and block");
  check(fs->f_blocks == RECORD_BLOCKS && fs->f_bavail == RECORD_AVAILABLE, "statfs counts");
  check(fs->f_fsid.__val[1] == RECORD_FSID_HIGH && fs->f_flags == RECORD_FLAGS, "statfs fsid, flags");
}

// musl's statvfs: a zero fragment size falls back to the block size, the
// available inodes are the free ones and the fsid is its low word.
static void expect_statvfs(const struct statvfs *vfs) {
  check(vfs->f_bsize == RECORD_BLOCK && vfs->f_frsize == RECORD_BLOCK, "statvfs sizes");
  check(vfs->f_blocks == RECORD_BLOCKS && vfs->f_bfree == RECORD_FREE &&
        vfs->f_bavail == RECORD_AVAILABLE, "statvfs blocks");
  check(vfs->f_files == RECORD_FILES && vfs->f_ffree == RECORD_FREE_FILES &&
        vfs->f_favail == RECORD_FREE_FILES, "statvfs files");
  check(vfs->f_fsid == RECORD_FSID_LOW && vfs->f_flag == RECORD_FLAGS, "statvfs fsid, flag");
  check(vfs->f_namemax == RECORD_NAME_MAX && vfs->f_type == TMPFS_MAGIC, "statvfs name, type");
}

static void expect_sysinfo(void) {
  struct sysinfo info;
  memset(&info, RESERVED_BYTE, sizeof info);
  check(sysinfo(&info) == 0, "sysinfo");
  check(info.uptime == RECORD_UPTIME && info.loads[0] == RECORD_LOAD, "sysinfo uptime, load");
  check(info.totalram == RECORD_RAM && info.freeram == RECORD_FREE_RAM, "sysinfo memory");
  check(info.procs == RECORD_PROCS && info.mem_unit == RECORD_MEM_UNIT, "sysinfo procs, unit");
  check(info.sharedram == 0 && info.totalswap == 0 && info.pad == 0, "sysinfo unset fields");
  for (size_t i = 0; i < sizeof info.__reserved; i++)
    check(info.__reserved[i] == 0, "sysinfo reserved bytes");
}

static void check_statistics(void) {
  struct statfs fs;
  struct statvfs vfs;
  check(statfs("/w/sub", &fs) == 0, "statfs");
  expect_statfs(&fs);
  check(fstatfs(STDOUT_FILENO, &fs) == 0, "fstatfs");
  expect_statfs(&fs);
  check(statvfs("/w/sub", &vfs) == 0, "statvfs");
  expect_statvfs(&vfs);
  check(fstatvfs(STDOUT_FILENO, &vfs) == 0, "fstatvfs");
  expect_statvfs(&vfs);
  expect_sysinfo();
  expect_error(statfs("", &fs), ENOENT, "empty statfs path");

  failure = EIO;
  struct sysinfo info = {.uptime = RECORD_UPTIME};
  expect_error(statfs("/w/sub", &fs), EIO, "statfs error");
  expect_error(fstatfs(STDOUT_FILENO, &fs), EIO, "fstatfs error");
  expect_error(statvfs("/w/sub", &vfs), EIO, "statvfs error");
  expect_error(fstatvfs(STDOUT_FILENO, &vfs), EIO, "fstatvfs error");
  expect_error(sysinfo(&info), EIO, "sysinfo error");
  check(info.uptime == RECORD_UPTIME, "failed sysinfo changed the caller's record");
  check(path_calls == 4 && fd_calls == 4 && info_calls == 2, "hook calls");
  check_load_error(EIO);
  check(info_calls == 3, "failed getloadavg called sysinfo once");
  failure = 0;

  const double expected[] = {3.5, 0.25, 7.125};
  for (int n = 1; n <= 4; n++) {
    double values[] = {-1, -1, -1, -1};
    int count = n > 3 ? 3 : n;
    unsigned before = info_calls;
    check(getloadavg(values, n) == count, "getloadavg count");
    check(info_calls == before + 1, "one sample per call");
    for (int i = 0; i < 4; i++)
      check(values[i] == (i < count ? expected[i] : -1), "load order, fractions and bounds");
  }
}
#else
static void check_statistics(void) {
  struct statfs fs;
  struct statvfs vfs;
  struct sysinfo info;
  expect_error(statfs("/w", &fs), ENOSYS, "stock statfs");
  expect_error(fstatfs(STDOUT_FILENO, &fs), ENOSYS, "stock fstatfs");
  expect_error(statvfs("/w", &vfs), ENOSYS, "stock statvfs");
  expect_error(fstatvfs(STDOUT_FILENO, &vfs), ENOSYS, "stock fstatvfs");
  expect_error(sysinfo(&info), ENOSYS, "stock sysinfo");
  check_load_error(ENOSYS);
}
#endif

int main(void) {
  _Static_assert(PROC_SUPER_MAGIC == 0x9fa0 && DEVPTS_SUPER_MAGIC == 0x1cd1, "magic");
  _Static_assert(AFS_SUPER_MAGIC == 0x5346414F && CODA_SUPER_MAGIC == 0x73757245, "AFS and Coda");
  _Static_assert(NCP_SUPER_MAGIC == 0x564c && NFS_SUPER_MAGIC == 0x6969, "NCP and NFS");
  _Static_assert(SMB_SUPER_MAGIC == 0x517B && USBDEVICE_SUPER_MAGIC == 0x9fa2, "SMB and USB");
  check(getloadavg(NULL, 0) == 0, "empty load request");
  check(getloadavg(NULL, -1) == -1, "negative load count");
  check_statistics();
  check_mount();
  check_utmp();
  puts("fsinfo ok");
  return 0;
}
