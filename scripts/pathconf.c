// What fpathconf and pathconf answer, for pathconf.sh. The first part is the same on Linux for a
// file on any filesystem: cc scripts/pathconf.c. It writes "file" in the current folder.
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <unistd.h>

#define NAME(name) {name, #name}
struct name { int id; const char *text; };

static const struct name same[] = {
    NAME(_PC_MAX_CANON), NAME(_PC_MAX_INPUT), NAME(_PC_NAME_MAX), NAME(_PC_PATH_MAX),
    NAME(_PC_PIPE_BUF), NAME(_PC_CHOWN_RESTRICTED), NAME(_PC_NO_TRUNC), NAME(_PC_VDISABLE),
    NAME(_PC_PRIO_IO), NAME(_PC_SOCK_MAXBUF), NAME(_PC_REC_INCR_XFER_SIZE),
    NAME(_PC_REC_MAX_XFER_SIZE), NAME(_PC_SYMLINK_MAX), NAME(_PC_2_SYMLINKS), {999, "999"}, {-1, "-1"},
};
#ifdef __wasm__
// These depend on the filesystem, or glibc has no answer.
static const struct { struct name name; long value; } own[] = {
    {NAME(_PC_LINK_MAX), 127}, {NAME(_PC_SYNC_IO), 1}, {NAME(_PC_ASYNC_IO), -1},
    {NAME(_PC_FILESIZEBITS), 64}, {NAME(_PC_REC_MIN_XFER_SIZE), 4096},
    {NAME(_PC_REC_XFER_ALIGN), 4096}, {NAME(_PC_ALLOC_SIZE_MIN), 4096},
};
#endif

int main(void) {
  int file = open("file", O_CREAT | O_RDWR, 0644);
  for (size_t i = 0; i < sizeof same / sizeof *same; i++) {
    errno = 0;
    long by_file = fpathconf(file, same[i].id), by_path = pathconf("file", same[i].id);
    printf("%s: %ld %ld%s\n", same[i].text, by_file, by_path, errno == EINVAL ? " EINVAL" : errno ? " errno" : "");
  }
#ifdef __wasm__
  for (size_t i = 0; i < sizeof own / sizeof *own; i++) {
    long value = fpathconf(file, own[i].name.id);
    if (value == own[i].value) continue;
    printf("%s: %ld, not %ld\n", own[i].name.text, value, own[i].value);
    return 1;
  }
#endif
  return 0;
}
