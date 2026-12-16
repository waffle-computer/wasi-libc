// Waffle: opendirat with AT_FDCWD and absolute paths, as at_fdcwd.c handles
// the other *at functions. No public header declares it, so a program may
// define its own, as procps-ng and gnulib do. It lives alone so that a link
// pulls it in only when nothing else defines opendirat; the symbol stays for
// language bindings.

#include <dirent.h>
#include <fcntl.h>
#include <wasi/libc-nocwd.h>

DIR *opendirat(int dirfd, const char *path);

DIR *opendirat(int dirfd, const char *path) {
  if (dirfd == AT_FDCWD || path[0] == '/') {
    return opendir(path);
  }

  return __wasilibc_nocwd_opendirat(dirfd, path);
}
