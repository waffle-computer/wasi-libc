#ifndef _STDIO_IMPL_H
#define _STDIO_IMPL_H

#include <stdio.h>
#if defined(__wasilibc_unmodified_upstream)
#include "syscall.h"
#endif

#define UNGET 8

/* What fopen, stdin and stdout hold. Waffle: as much as glibc's streams, which
 * have the st_blksize of their file, 4096 here for every kind. BUFSIZ stays as
 * it is, because programs put arrays of that size on their stack. */
#ifdef __wasilibc_unmodified_upstream
#define STREAM_BUFFER BUFSIZ
#else
#define STREAM_BUFFER 4096
#endif

#include "lock.h"

#define FFINALLOCK(f) ((f)->lock>=0 ? __lockfile((f)) : 0)
#define FLOCK(f) int __need_unlock = ((f)->lock>=0 ? __lockfile((f)) : 0)
#define FUNLOCK(f) do { if (__need_unlock) __unlockfile((f)); } while (0)
#define __STDIO_LOCK_INIT -1
#define __STDIO_LOCK_RESET(lock) do { (lock) = -1; } while (0)

#define F_PERM 1
#define F_NORD 4
#define F_NOWR 8
#define F_EOF 16
#define F_ERR 32
#define F_SVB 64
#define F_APP 128

enum __stdio_ops {
	__STDIO_OP_NONE = 0,
	__STDIO_OP_FD,
	__STDIO_OP_STDOUT,
	__STDIO_OP_SN,
	__STDIO_OP_STRING,
	__STDIO_OP_SW,
	__STDIO_OP_WSTRING,
	__STDIO_OP_WCSTO,
	__STDIO_OP_MEM,
	__STDIO_OP_MEMSTREAM,
	__STDIO_OP_WMEMSTREAM,
	__STDIO_OP_COOKIE,
};

struct _IO_FILE {
	unsigned flags;
	unsigned char *rpos, *rend;
#ifdef __wasilibc_unmodified_upstream
	int (*close)(FILE *);
#endif
	unsigned char *wend, *wpos;
#ifdef __wasilibc_unmodified_upstream // WASI doesn't need backwards-compatibility fields.
	unsigned char *mustbezero_1;
#endif
	unsigned char *wbase;
#ifdef __wasilibc_unmodified_upstream
	size_t (*read)(FILE *, unsigned char *, size_t);
	size_t (*write)(FILE *, const unsigned char *, size_t);
	off_t (*seek)(FILE *, off_t, int);
#else
	unsigned char ops;
#endif
	unsigned char *buf;
	size_t buf_size;
	FILE *prev, *next;
	int fd;
#if defined(__wasilibc_unmodified_upstream) || defined(__wasip1__) // Waffle: popen
	int pipe_pid;
#endif
	long lockcount;
	int mode;
	volatile int lock;
	int lbf;
	void *cookie;
	off_t off;
	char *getln_buf;
#ifdef __wasilibc_unmodified_upstream // WASI doesn't need backwards-compatibility fields.
	void *mustbezero_2;
#endif
	unsigned char *shend;
	off_t shlim, shcnt;
	FILE *prev_locked, *next_locked;
	struct __locale_struct *locale;
	/* Waffle: what lies before this in the buffer comes from ungetc. */
	unsigned char *pushed_end;
};

extern hidden FILE *volatile __stdin_used;
extern hidden FILE *volatile __stdout_used;
extern hidden FILE *volatile __stderr_used;

int __lockfile(FILE *);
void __unlockfile(FILE *);

hidden size_t __stdio_read(FILE *, unsigned char *, size_t);
hidden size_t __stdio_write(FILE *, const unsigned char *, size_t);
#ifdef __wasilibc_unmodified_upstream
hidden size_t __stdout_write(FILE *, const unsigned char *, size_t);
#else
hidden void __stdout_begin(FILE *);
#endif
hidden off_t __stdio_seek(FILE *, off_t, int);
hidden int __stdio_close(FILE *);

#ifndef __wasilibc_unmodified_upstream
hidden size_t __wasi_stdio_read(FILE *, unsigned char *, size_t);
hidden size_t __wasi_stdio_write(FILE *, const unsigned char *, size_t);
hidden off_t __wasi_stdio_seek(FILE *, off_t, int);
hidden int __wasi_stdio_close(FILE *);

extern hidden const unsigned char __wasi_stdio_read_needed;
extern hidden const unsigned char __wasi_stdio_write_needed;
extern hidden const unsigned char __wasi_stdio_stdout_begin_needed;
extern hidden const unsigned char __wasi_stdio_seek_needed;
extern hidden const unsigned char __wasi_stdio_close_needed;

#define __STDIO_USE_OPS(...) \
	static __attribute__((__used__)) const void *const __stdio_op_refs[] = { __VA_ARGS__ }

hidden size_t __wasi_stdio_sn_write(FILE *, const unsigned char *, size_t);
hidden size_t __wasi_stdio_string_read(FILE *, unsigned char *, size_t);
hidden size_t __wasi_stdio_sw_write(FILE *, const unsigned char *, size_t);
hidden size_t __wasi_stdio_wstring_read(FILE *, unsigned char *, size_t);
hidden size_t __wasi_stdio_wcsto_read(FILE *, unsigned char *, size_t);
hidden void __wasi_stdio_wcsto_init(FILE *, unsigned char *, size_t, const void *);
hidden size_t __wasi_stdio_mem_read(FILE *, unsigned char *, size_t);
hidden size_t __wasi_stdio_mem_write(FILE *, const unsigned char *, size_t);
hidden off_t __wasi_stdio_mem_seek(FILE *, off_t, int);
hidden size_t __wasi_stdio_memstream_write(FILE *, const unsigned char *, size_t);
hidden off_t __wasi_stdio_memstream_seek(FILE *, off_t, int);
hidden size_t __wasi_stdio_wmemstream_write(FILE *, const unsigned char *, size_t);
hidden off_t __wasi_stdio_wmemstream_seek(FILE *, off_t, int);
hidden size_t __wasi_stdio_cookie_read(FILE *, unsigned char *, size_t);
hidden size_t __wasi_stdio_cookie_write(FILE *, const unsigned char *, size_t);
hidden off_t __wasi_stdio_cookie_seek(FILE *, off_t, int);
hidden int __wasi_stdio_cookie_close(FILE *);
#endif

hidden int __toread(FILE *);
hidden int __towrite(FILE *);

hidden void __stdio_exit(void);
hidden void __stdio_exit_needed(void);

#ifdef __wasilibc_unmodified_upstream // wasm has no "protected" visibility
#if defined(__PIC__) && (100*__GNUC__+__GNUC_MINOR__ >= 303)
__attribute__((visibility("protected")))
#endif
#endif
int __overflow(FILE *, int), __uflow(FILE *);

hidden int __fseeko(FILE *, off_t, int);
hidden int __fseeko_unlocked(FILE *, off_t, int);
hidden off_t __ftello(FILE *);
hidden off_t __ftello_unlocked(FILE *);
hidden size_t __fwritex(const unsigned char *, size_t, FILE *);
hidden int __putc_unlocked(int, FILE *);

hidden FILE *__fdopen(int, const char *);
hidden int __fmodeflags(const char *);

hidden FILE *__ofl_add(FILE *f);
hidden FILE **__ofl_lock(void);
hidden void __ofl_unlock(void);

struct __pthread;
hidden void __register_locked_file(FILE *, struct __pthread *);
hidden void __unlist_locked_file(FILE *);
hidden void __do_orphaned_stdio_locks(void);

#define MAYBE_WAITERS 0x40000000

hidden void __getopt_msg(const char *, const char *, const char *, size_t);

#define feof(f) ((f)->flags & F_EOF)
#define ferror(f) ((f)->flags & F_ERR)

#define getc_unlocked(f) \
	( ((f)->rpos != (f)->rend) ? *(f)->rpos++ : __uflow((f)) )

#define putc_unlocked(c, f) \
	( (((unsigned char)(c)!=(f)->lbf && (f)->wpos!=(f)->wend)) \
	? *(f)->wpos++ = (unsigned char)(c) \
	: __overflow((f),(unsigned char)(c)) )

/* Caller-allocated FILE * operations */
hidden FILE *__fopen_rb_ca(const char *, FILE *, unsigned char *, size_t);
hidden int __fclose_ca(FILE *);

#endif
