#ifndef WAFFLE_SEM_NAMED_H
#define WAFFLE_SEM_NAMED_H

#include <features.h>
#include <limits.h>
#include <semaphore.h>
#include <time.h>

/* Waffle: a named semaphore is counted by the filesystem kernel, which holds
 * its file, because two processes share no memory to wait on. sem_open hands
 * out a sem_t whose __val[2] is SEM_NAMED_MARK, which sem_init never writes,
 * and whose __val[3] is the kernel's id for it. __val[0] stays 0, so no
 * unnamed code can take a unit from it. Each public call tests the mark and
 * branches to its __sem_named_ function, which only sem_open.o defines. */

#define SEM_NAMED_MARK 0x4d455357
#define SEM_NAMED_ID 3

/* glibc's names: /dev/shm/sem.NAME, so sem_open("/x") and shm_open("/x")
 * name different files. The prefix and NAME fit in one directory entry. */
#define SEM_NAMED_DIR "/dev/shm/"
#define SEM_NAMED_PREFIX "sem."
#define SEM_NAMED_NAME_MAX (NAME_MAX - (sizeof SEM_NAMED_PREFIX - 1))
#define SEM_NAMED_PATH_MAX \
	(sizeof SEM_NAMED_DIR + sizeof SEM_NAMED_PREFIX - 2 + SEM_NAMED_NAME_MAX + 1)

static inline int __sem_is_named(const sem_t *sem)
{
	return sem->__val[2] == SEM_NAMED_MARK;
}

/* Writes the file's path for NAME, with leading slashes ignored, into buf.
 * Returns 0, EINVAL for an empty name or a slash inside it, or ENAMETOOLONG. */
hidden int __sem_named_path(const char *name, char buf[static SEM_NAMED_PATH_MAX]);

/* Each returns 0, or -1 with errno, as the public call it serves. */
weak hidden int __sem_named_post(sem_t *);
weak hidden int __sem_named_trywait(sem_t *);
weak hidden int __sem_named_timedwait(sem_t *restrict, const struct timespec *restrict);
weak hidden int __sem_named_getvalue(sem_t *restrict, int *restrict);

#endif
