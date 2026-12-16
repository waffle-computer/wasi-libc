#ifndef __wasilibc___header_fcntl_h
#define __wasilibc___header_fcntl_h

#include <__mode_t.h>
#include <__seek.h>

#define O_APPEND 0x0001
#define O_DSYNC 0x0002
#define O_NONBLOCK 0x0004
#define O_RSYNC 0x0008
#define O_SYNC 0x0010
#define O_CREAT (0x0001 << 12)
#define O_DIRECTORY (0x0002 << 12)
#define O_EXCL (0x0004 << 12)
#define O_TRUNC (0x0008 << 12)

#define O_NOFOLLOW (0x01000000)
#define O_EXEC (0x02000000)
#define O_RDONLY (0x04000000)
#define O_SEARCH (0x08000000)
/*
 * O_PATH names an inode without opening it. It takes O_SEARCH's bit, and
 * O_SEARCH and O_EXEC open path-only too, as in musl on Linux, where all three
 * are O_PATH. Only O_DIRECTORY, O_NOFOLLOW and O_CLOEXEC keep their meaning.
 */
#define O_PATH O_SEARCH
#define O_WRONLY (0x10000000)

/*
 * O_CLOEXEC sets Waffle's close-on-exec descriptor flag when the program links
 * waffle-process.o. Stock WASI has no exec, so libc ignores it there.
 */
#define O_CLOEXEC (0x20000000)

/*
 * O_TTY_INIT is defined to be zero, meaning that WASI implementations are
 * expected to always initialize a terminal the first time it's opened.
 */
#define O_TTY_INIT (0)

/*
 * O_NOCTTY prevents opening a terminal device from making it the process's
 * controlling terminal. Carried through Waffle's path_open_mode hook; stock
 * WASI hosts without that hook fall back to plain Preview 1 path_open.
 */
#define O_NOCTTY (0x40000000)

#define O_RDWR (O_RDONLY | O_WRONLY)
#define O_ACCMODE (O_EXEC | O_RDWR | O_SEARCH)

#define POSIX_FADV_NORMAL 0
#define POSIX_FADV_SEQUENTIAL 1
#define POSIX_FADV_RANDOM 2
#define POSIX_FADV_WILLNEED 3
#define POSIX_FADV_DONTNEED 4
#define POSIX_FADV_NOREUSE 5

#define F_GETFD (1)
#define F_SETFD (2)
#define F_GETFL (3)
#define F_SETFL (4)
#define F_DUPFD (5)
#define F_DUPFD_CLOEXEC (6)
#define F_GETLK (7)
#define F_SETLK (8)
#define F_SETLKW (9)

#define F_ADD_SEALS 1033
#define F_GET_SEALS 1034
#define F_SEAL_SEAL 0x0001
#define F_SEAL_SHRINK 0x0002
#define F_SEAL_GROW 0x0004
#define F_SEAL_WRITE 0x0008
#define F_SEAL_FUTURE_WRITE 0x0010
#define F_SEAL_EXEC 0x0020

#define F_RDLCK (0)
#define F_WRLCK (1)
#define F_UNLCK (2)

#define FD_CLOEXEC (1)

#define AT_EACCESS (0x0)
#define AT_SYMLINK_NOFOLLOW (0x1)
#define AT_SYMLINK_FOLLOW (0x2)
#define AT_REMOVEDIR (0x4)
#define AT_EMPTY_PATH (0x8)

#define AT_FDCWD (-2)

#endif
