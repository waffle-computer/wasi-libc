// Only the page mounts filesystems, so a guest has no mount privilege, as a
// Linux process without CAP_SYS_ADMIN: every call fails with EPERM.
#include <errno.h>
#include <sys/mount.h>

static int mount_denied(void) {
  errno = EPERM;
  return -1;
}

int mount(const char *source, const char *target, const char *type,
          unsigned long flags, const void *data) {
  (void)source;
  (void)target;
  (void)type;
  (void)flags;
  (void)data;
  return mount_denied();
}

int umount(const char *target) {
  (void)target;
  return mount_denied();
}

int umount2(const char *target, int flags) {
  (void)target;
  (void)flags;
  return mount_denied();
}
