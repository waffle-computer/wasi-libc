#include <sys/utsname.h>
#ifdef __wasilibc_unmodified_upstream // Implement uname with placeholders
#include "syscall.h"
#else
#include <errno.h>
#include <string.h>
#include <wasi/waffle_posix.h>

/* Programs and build scripts look for Linux here, and Waffle behaves as Linux does. The kernel
 * tells its release; a plain link has no kernel to ask. The node's name is one that resolves. */
#define SYSTEM "Linux"
#define NODE "localhost"
#define VERSION "#1 Waffle"
#define NO_RELEASE "0.0.0"
#endif

int uname(struct utsname *uts)
{
#ifdef __wasilibc_unmodified_upstream // Implement uname with placeholders
	return syscall(SYS_uname, uts);
#else
	__wasi_errno_t err = ENOSYS;
	if (__waffle_uname_release_hook)
		err = __waffle_uname_release_hook(uts->release, sizeof uts->release);
	if (err && err != ENOSYS) {
		errno = err;
		return -1;
	}
	if (err == ENOSYS) strcpy(uts->release, NO_RELEASE);
	strcpy(uts->sysname, SYSTEM);
	strcpy(uts->nodename, NODE);
	strcpy(uts->version, VERSION);
#if defined(__wasm32__)
	strcpy(uts->machine, "wasm32");
#elif defined(__wasm64__)
	strcpy(uts->machine, "wasm64");
#else
	strcpy(uts->machine, "unknown");
#endif
#ifdef _GNU_SOURCE
	strcpy(uts->domainname, "(none)");
#else
	strcpy(uts->__domainname, "(none)");
#endif
	return 0;
#endif
}
