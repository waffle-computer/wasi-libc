#ifndef WASI_START_ARGS_H
#define WASI_START_ARGS_H

/*
 * What wasi_thread_start reads. The offsets of "stack" and "tls_base" are
 * hardcoded there.
 */
struct start_args {
	void *stack;
	void *tls_base;
	void *(*start_func)(void *);
	void *start_arg;
};

#endif
