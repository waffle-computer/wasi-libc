#include <semaphore.h>
#if defined(__wasip1__) && !defined(__wasilibc_unmodified_upstream)
#include <errno.h>
#include <string.h>
#include <unistd.h>
#include <wasi/waffle_posix.h>
#include "waffle_sem_named.h"

#define SEM_NAMED_START SEM_NAMED_DIR SEM_NAMED_PREFIX

/* As glibc: "." and ".." are names too, so they need no check. */
int __sem_named_path(const char *name, char buf[static SEM_NAMED_PATH_MAX])
{
	while (*name == '/') name++;
	size_t len = __strchrnul(name, '/') - name;
	if (!len || name[len]) return EINVAL;
	if (len > SEM_NAMED_NAME_MAX) return ENAMETOOLONG;
	memcpy(buf, SEM_NAMED_START, sizeof SEM_NAMED_START - 1);
	memcpy(buf + sizeof SEM_NAMED_START - 1, name, len + 1);
	return 0;
}

int sem_unlink(const char *name)
{
	/* Without Waffle's profile there are no named semaphores to remove. */
	if (!__waffle_sem_attach_hook) {
		errno = ENOSYS;
		return -1;
	}
	char path[SEM_NAMED_PATH_MAX];
	/* As on Linux, a name that cannot exist is ENOENT. */
	if (__sem_named_path(name, path)) {
		errno = ENOENT;
		return -1;
	}
	return unlink(path);
}
#else
#include <sys/mman.h>

int sem_unlink(const char *name)
{
	return shm_unlink(name);
}
#endif
