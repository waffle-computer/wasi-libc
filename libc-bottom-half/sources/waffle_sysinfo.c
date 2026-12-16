#include <wasi/api.h>
#if !defined(__wasip1__)
#error "waffle_sysinfo.c is only built for WASI preview 1"
#endif
// sysinfo over the Waffle profile's runtime_fs.sysinfo, which writes Linux's
// 32-bit record. musl's struct sysinfo continues with reserved bytes, which
// stay zero. Without waffle-process.o it fails with ENOSYS.
#include <errno.h>
#include <string.h>
#include <sys/sysinfo.h>
#include <wasi/waffle_posix.h>

int sysinfo(struct sysinfo *info) {
  if (!__waffle_sysinfo_hook) {
    errno = ENOSYS;
    return -1;
  }
  struct sysinfo record;
  memset(&record, 0, sizeof record);
  __wasi_errno_t error = __waffle_sysinfo_hook(&record);
  if (error != 0) {
    errno = error;
    return -1;
  }
  *info = record;
  return 0;
}
