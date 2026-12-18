#if defined(__wasip1__) && !defined(__wasilibc_unmodified_upstream)
/* Waffle: the filesystem kernel counts on the file (waffle_sem_named.h), so
 * sem_open attaches the file instead of mapping it. The steps are musl's:
 * open the file, or create a temporary one and link it to the name. The node
 * is allocated and the file attached before the link, so running out of
 * memory or ids leaves no name behind. */
#include <semaphore.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <wasi/waffle_cancel.h>
#include <wasi/waffle_posix.h>
#include "lock.h"
#include "waffle_sem_named.h"

#define malloc __libc_malloc
#define free __libc_free

/* One named semaphore of this process, by file. sem is what sem_open returns,
 * once for every reference. */
struct named {
	sem_t sem;
	dev_t dev;
	ino_t ino;
	int refs;
	struct named *next;
};

static struct named *head;
/* Guards head and every node's refs. Nothing is allocated and the kernel is
 * not called under it. fork takes it (waffle-continuation-fork.c), so the
 * child's list is whole. */
#ifdef __wasm_atomics__
DECLARE_WEAK_LOCK(__waffle_sem_lock, hidden);
#define lock __waffle_sem_lock
#else
DECLARE_WEAK_LOCK(lock, static);
#endif

#define FLAGS (O_RDWR|O_NOFOLLOW|O_CLOEXEC|O_NONBLOCK)
#define TEMP_TEMPLATE SEM_NAMED_DIR SEM_NAMED_PREFIX "XXXXXX"
#define TEMP_NAME_AT (sizeof TEMP_TEMPLATE - sizeof "XXXXXX")
/* create's answer when the name was taken first and an open may find it */
#define RETRY_OPEN 1
#define NS_PER_S 1000000000

static uint32_t id_of(const sem_t *sem)
{
	return sem->__val[SEM_NAMED_ID];
}

static int fail(int error)
{
	errno = error;
	return -1;
}

/* Called with the lock held. */
static struct named *find(dev_t dev, ino_t ino)
{
	struct named *n = head;
	while (n && (n->dev != dev || n->ino != ino)) n = n->next;
	return n;
}

/* Called with the lock held: one more reference to n, or 0 and EMFILE. */
static struct named *share(struct named *n)
{
	if (n->refs == INT_MAX) {
		errno = EMFILE;
		return 0;
	}
	n->refs++;
	return n;
}

/* Keeps the attached semaphore `id` of the file st describes. When another
 * thread kept the same file first, `id` is closed and that node shared. */
static struct named *keep(uint32_t id, const struct stat *st, struct named *fresh)
{
	WEAK_LOCK(lock);
	struct named *n = find(st->st_dev, st->st_ino);
	if (n) {
		n = share(n);
		WEAK_UNLOCK(lock);
		__waffle_sem_detach_hook(id);
		return n;
	}
	memset(&fresh->sem, 0, sizeof fresh->sem);
	fresh->sem.__val[2] = SEM_NAMED_MARK;
	fresh->sem.__val[SEM_NAMED_ID] = id;
	fresh->dev = st->st_dev;
	fresh->ino = st->st_ino;
	fresh->refs = 1;
	fresh->next = head;
	head = fresh;
	WEAK_UNLOCK(lock);
	return fresh;
}

/* The semaphore of the file fd names. Closes fd. */
static struct named *adopt(int fd, struct named *fresh)
{
	struct stat st;
	if (fstat(fd, &st)) {
		close(fd);
		return 0;
	}
	WEAK_LOCK(lock);
	struct named *n = find(st.st_dev, st.st_ino);
	if (n) n = share(n);
	WEAK_UNLOCK(lock);
	if (n) {
		close(fd);
		return n;
	}
	uint32_t id;
	int error = __waffle_sem_attach_hook(fd, &id);
	close(fd);
	if (error) {
		errno = error;
		return 0;
	}
	return keep(id, &st, fresh);
}

/* Writes a semaphore holding value into the new file fd names, and its
 * identity into st. Returns 0 or an errno. */
static int fill(int fd, unsigned value, struct stat *st)
{
	/* sem_init leaves words unwritten, and the file must not get stack bytes. */
	sem_t initial = {0};
	sem_init(&initial, 1, value);
	ssize_t written = write(fd, &initial, sizeof initial);
	if (written < 0 || fstat(fd, st)) return errno;
	/* A short write to a regular file means the filesystem is full. */
	return written == sizeof initial ? 0 : ENOSPC;
}

/* Creates the semaphore under `path`: 0 with *out set, RETRY_OPEN when the
 * name exists and exclusive is 0, or -1 with errno. */
static int create(const char *path, int exclusive, mode_t mode, unsigned value,
                  struct named *fresh, struct named **out)
{
	char temp[] = TEMP_TEMPLATE;
	int fd;
	do {
		if (!__randname(temp + TEMP_NAME_AT)) return -1;
		fd = open(temp, O_CREAT|O_EXCL|FLAGS, mode);
	} while (fd < 0 && errno == EEXIST);
	if (fd < 0) return -1;

	struct stat st;
	uint32_t id;
	int error = fill(fd, value, &st);
	if (!error) error = __waffle_sem_attach_hook(fd, &id);
	close(fd);
	if (error) {
		unlink(temp);
		return fail(error);
	}
	error = link(temp, path) ? errno : 0;
	unlink(temp);
	if (!error) {
		*out = keep(id, &st, fresh);
		return *out ? 0 : -1;
	}
	__waffle_sem_detach_hook(id);
	if (error == EEXIST && !exclusive) return RETRY_OPEN;
	return fail(error);
}

static struct named *open_named(const char *path, int flags, mode_t mode, unsigned value,
                                struct named *fresh)
{
	int exclusive = (flags & (O_CREAT|O_EXCL)) == (O_CREAT|O_EXCL);
	for (;;) {
		if (!exclusive) {
			int fd = open(path, FLAGS);
			if (fd >= 0) return adopt(fd, fresh);
			if (errno != ENOENT || !(flags & O_CREAT)) return 0;
		}
		/* As on Linux, only a semaphore being created checks the value. */
		if (value > SEM_VALUE_MAX) {
			errno = EINVAL;
			return 0;
		}
		struct named *n;
		int done = create(path, exclusive, mode, value, fresh, &n);
		if (done != RETRY_OPEN) return done ? 0 : n;
	}
}

sem_t *sem_open(const char *name, int flags, ...)
{
	if (!__waffle_sem_attach_hook) {
		errno = ENOSYS;
		return SEM_FAILED;
	}
	char path[SEM_NAMED_PATH_MAX];
	int error = __sem_named_path(name, path);
	if (error) {
		errno = error;
		return SEM_FAILED;
	}
	mode_t mode = 0;
	unsigned value = 0;
	if (flags & O_CREAT) {
		va_list ap;
		va_start(ap, flags);
		mode = va_arg(ap, mode_t);
		value = va_arg(ap, unsigned);
		va_end(ap);
	}
	struct named *fresh = malloc(sizeof *fresh);
	if (!fresh) return SEM_FAILED;

	int cs;
	pthread_setcancelstate(PTHREAD_CANCEL_DISABLE, &cs);
	struct named *n = open_named(path, flags, mode, value, fresh);
	pthread_setcancelstate(cs, 0);
	if (n != fresh) free(fresh);
	return n ? &n->sem : SEM_FAILED;
}

int sem_close(sem_t *sem)
{
	WEAK_LOCK(lock);
	struct named **at = &head;
	while (*at && &(*at)->sem != sem) at = &(*at)->next;
	struct named *n = *at;
	if (!n) {
		WEAK_UNLOCK(lock);
		return fail(EINVAL);
	}
	if (--n->refs) {
		WEAK_UNLOCK(lock);
		return 0;
	}
	*at = n->next;
	WEAK_UNLOCK(lock);
	__waffle_sem_detach_hook(id_of(sem));
	/* Memory that held a named semaphore must not look like one. */
	n->sem.__val[2] = 0;
	free(n);
	return 0;
}

static int result(int error)
{
	return error ? fail(error) : 0;
}

int __sem_named_post(sem_t *sem)
{
	return result(__waffle_sem_post_hook(id_of(sem)));
}

int __sem_named_trywait(sem_t *sem)
{
	return result(__waffle_sem_wait_hook(id_of(sem), __WAFFLE_SEM_WAIT_TRY, 0));
}

/* at in nanoseconds. A time before 1970 becomes 0, which has passed too, and
 * one past the range becomes the last that fits, which never comes either. */
static int64_t deadline_ns(const struct timespec *at)
{
	if (at->tv_sec < 0) return 0;
	if (at->tv_sec > (INT64_MAX - at->tv_nsec) / NS_PER_S) return INT64_MAX;
	return at->tv_sec * NS_PER_S + at->tv_nsec;
}

int __sem_named_timedwait(sem_t *restrict sem, const struct timespec *restrict at)
{
	uint32_t id = id_of(sem);
	/* As musl: a bad time is EINVAL only when the call would wait, and a
	 * pending cancel acts first. */
	if (at && (at->tv_nsec < 0 || at->tv_nsec >= NS_PER_S)) {
		__waffle_cancel_test_entry();
		__wasi_errno_t error = __waffle_sem_wait_hook(id, __WAFFLE_SEM_WAIT_TRY, 0);
		return result(error == EAGAIN ? EINVAL : error);
	}
	uint32_t mode = at ? __WAFFLE_SEM_WAIT_UNTIL : __WAFFLE_SEM_WAIT_BLOCK;
	int64_t deadline = at ? deadline_ns(at) : 0;
	/* A cancellation point (wasi/waffle_cancel.h), with its window in the hook. */
	int outer = __waffle_cancel_point_enter();
	__wasi_errno_t error = __waffle_sem_wait_hook(id, mode, deadline);
	return result(__waffle_cancel_point_leave(outer, error));
}

int __sem_named_getvalue(sem_t *restrict sem, int *restrict valp)
{
	uint32_t value;
	__wasi_errno_t error = __waffle_sem_getvalue_hook(id_of(sem), &value);
	if (error) return fail(error);
	*valp = value;
	return 0;
}
#else
#include <semaphore.h>
#ifdef __wasilibc_unmodified_upstream
#include <sys/mman.h>
#endif
#include <limits.h>
#include <fcntl.h>
#include <unistd.h>
#include <string.h>
#include <stdarg.h>
#include <errno.h>
#include <time.h>
#include <stdio.h>
#include <sys/stat.h>
#include <stdlib.h>
#include <pthread.h>
#include "lock.h"
#include "fork_impl.h"

#define malloc __libc_malloc
#define calloc __libc_calloc
#define realloc undef
#define free undef

static struct {
	ino_t ino;
	sem_t *sem;
	int refcnt;
} *semtab;
static volatile int lock[1];
volatile int *const __sem_open_lockptr = lock;

#define FLAGS (O_RDWR|O_NOFOLLOW|O_CLOEXEC|O_NONBLOCK)

sem_t *sem_open(const char *name, int flags, ...)
{
#ifdef __wasilibc_unmodified_upstream
	va_list ap;
	mode_t mode;
	unsigned value;
	int fd, i, e, slot, first=1, cnt, cs;
	sem_t newsem;
	void *map;
	char tmp[64];
	struct timespec ts;
	struct stat st;
	char buf[NAME_MAX+10];

	if (!(name = __shm_mapname(name, buf)))
		return SEM_FAILED;

	LOCK(lock);
	/* Allocate table if we don't have one yet */
	if (!semtab && !(semtab = calloc(sizeof *semtab, SEM_NSEMS_MAX))) {
		UNLOCK(lock);
		return SEM_FAILED;
	}

	/* Reserve a slot in case this semaphore is not mapped yet;
	 * this is necessary because there is no way to handle
	 * failures after creation of the file. */
	slot = -1;
	for (cnt=i=0; i<SEM_NSEMS_MAX; i++) {
		cnt += semtab[i].refcnt;
		if (!semtab[i].sem && slot < 0) slot = i;
	}
	/* Avoid possibility of overflow later */
	if (cnt == INT_MAX || slot < 0) {
		errno = EMFILE;
		UNLOCK(lock);
		return SEM_FAILED;
	}
	/* Dummy pointer to make a reservation */
	semtab[slot].sem = (sem_t *)-1;
	UNLOCK(lock);

	flags &= (O_CREAT|O_EXCL);

	pthread_setcancelstate(PTHREAD_CANCEL_DISABLE, &cs);

	/* Early failure check for exclusive open; otherwise the case
	 * where the semaphore already exists is expensive. */
	if (flags == (O_CREAT|O_EXCL) && access(name, F_OK) == 0) {
		errno = EEXIST;
		goto fail;
	}

	for (;;) {
		/* If exclusive mode is not requested, try opening an
		 * existing file first and fall back to creation. */
		if (flags != (O_CREAT|O_EXCL)) {
			fd = open(name, FLAGS);
			if (fd >= 0) {
				if (fstat(fd, &st) < 0 ||
				    (map = mmap(0, sizeof(sem_t), PROT_READ|PROT_WRITE, MAP_SHARED, fd, 0)) == MAP_FAILED) {
					close(fd);
					goto fail;
				}
				close(fd);
				break;
			}
			if (errno != ENOENT)
				goto fail;
		}
		if (!(flags & O_CREAT))
			goto fail;
		if (first) {
			first = 0;
			va_start(ap, flags);
			mode = va_arg(ap, mode_t) & 0666;
			value = va_arg(ap, unsigned);
			va_end(ap);
			if (value > SEM_VALUE_MAX) {
				errno = EINVAL;
				goto fail;
			}
			sem_init(&newsem, 1, value);
		}
		/* Create a temp file with the new semaphore contents
		 * and attempt to atomically link it as the new name */
		clock_gettime(CLOCK_REALTIME, &ts);
		snprintf(tmp, sizeof(tmp), "/dev/shm/tmp-%d", (int)ts.tv_nsec);
		fd = open(tmp, O_CREAT|O_EXCL|FLAGS, mode);
		if (fd < 0) {
			if (errno == EEXIST) continue;
			goto fail;
		}
		if (write(fd, &newsem, sizeof newsem) != sizeof newsem || fstat(fd, &st) < 0 ||
		    (map = mmap(0, sizeof(sem_t), PROT_READ|PROT_WRITE, MAP_SHARED, fd, 0)) == MAP_FAILED) {
			close(fd);
			unlink(tmp);
			goto fail;
		}
		close(fd);
		e = link(tmp, name) ? errno : 0;
		unlink(tmp);
		if (!e) break;
		munmap(map, sizeof(sem_t));
		/* Failure is only fatal when doing an exclusive open;
		 * otherwise, next iteration will try to open the
		 * existing file. */
		if (e != EEXIST || flags == (O_CREAT|O_EXCL))
			goto fail;
	}

	/* See if the newly mapped semaphore is already mapped. If
	 * so, unmap the new mapping and use the existing one. Otherwise,
	 * add it to the table of mapped semaphores. */
	LOCK(lock);
	for (i=0; i<SEM_NSEMS_MAX && semtab[i].ino != st.st_ino; i++);
	if (i<SEM_NSEMS_MAX) {
		munmap(map, sizeof(sem_t));
		semtab[slot].sem = 0;
		slot = i;
		map = semtab[i].sem;
	}
	semtab[slot].refcnt++;
	semtab[slot].sem = map;
	semtab[slot].ino = st.st_ino;
	UNLOCK(lock);
	pthread_setcancelstate(cs, 0);
	return map;

fail:
	pthread_setcancelstate(cs, 0);
	LOCK(lock);
	semtab[slot].sem = 0;
	UNLOCK(lock);
	return SEM_FAILED;
#else
        return NULL;
#endif
}

int sem_close(sem_t *sem)
{
#ifdef __wasilibc_unmodified_upstream
	int i;
	LOCK(lock);
	for (i=0; i<SEM_NSEMS_MAX && semtab[i].sem != sem; i++);
	if (--semtab[i].refcnt) {
		UNLOCK(lock);
		return 0;
	}
	semtab[i].sem = 0;
	semtab[i].ino = 0;
	UNLOCK(lock);
	munmap(sem, sizeof *sem);
	return 0;
#else
        return ENOTSUP;
#endif
}
#endif
