// Waffle: sync(2) over the Waffle profile's runtime_fs.sync hook.
//
// A plain link has no hook, imports nothing, and returns cleanly.

#define _GNU_SOURCE
#include <unistd.h>
#include <wasi/waffle_posix.h>

void sync(void) {
  if (__waffle_sync_hook)
    (void)__waffle_sync_hook();
}
