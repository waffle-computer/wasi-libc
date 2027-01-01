#define _GNU_SOURCE
#include <string.h>
#include <stdlib.h>
#include "locale_impl.h"
#include "stdio_impl.h"
#include "getopt_impl.h"

char *optarg;
struct getopt_state __getopt_state;
int optind=1, opterr=1, optopt='?', __optreset;
weak_alias(__optreset, optreset);

static enum { INITIAL, STOP, RETURN, PERMUTE } order;
static int first, last;

void __getopt_msg(const char *a, const char *b, const char *c, size_t l)
{
	FILE *f = stderr;
	b = __lctrans_cur(b);
	FLOCK(f);
	fputs(a, f);
	fputs(b, f);
	fwrite(c, 1, l, f);
	fputs("'\n", f);
	FUNLOCK(f);
}

/* Move the completed option and any arguments before the skipped
 * operands [first,last). Leave argv untouched within a short cluster. */
static void exchange(char *const *argv)
{
	char **av = (char **)argv;
	if (first == last) {
		first = last = optind;
		return;
	}
	while (last < optind) {
		char *arg = av[last];
		memmove(av+first+1, av+first, (last-first)*sizeof *av);
		av[first++] = arg;
		last++;
	}
}

static int operand(const char *arg)
{
	return arg[0] != '-' || !arg[1];
}

int __getopt_prepare(int argc, char *const *argv, const char **spec, int posix)
{
	if (argc < 1 || optind < 0 || optind > argc) return -1;
	optarg = 0;
	optopt = __getopt_state.error;
	char prefix = **spec;
	if (prefix == '+' || prefix == '-') (*spec)++;

	/* Only a full reset re-reads the environment and ordering prefix. */
	if (!optind || __optreset || order == INITIAL) {
		if (!optind || __optreset) optind = 1;
		__optreset = 0;
		__getopt_state.next = 0;
		first = last = optind;
		if (prefix == '-') order = RETURN;
		else if (prefix == '+' || posix || getenv("POSIXLY_CORRECT")) order = STOP;
		else order = PERMUTE;
	}
	if (__getopt_state.next) return OPTION;

	if (last > optind) last = optind;
	if (first > optind) first = optind;
	if (order == PERMUTE) {
		exchange(argv);
		while (optind < argc && operand(argv[optind])) optind++;
		last = optind;
	}

	if (optind >= argc) {
		if (first != last) optind = first;
		return -1;
	}
	if (!strcmp(argv[optind], "--")) {
		optind++;
		exchange(argv);
		optind = first;
		last = argc;
		return -1;
	}
	if (!operand(argv[optind])) return OPTION;
	if (order == STOP) return -1;
	optarg = argv[optind++];
	return OPERAND;
}

int __getopt_short(int argc, char *const *argv, const char *spec, int longopts)
{
	if (!__getopt_state.next) __getopt_state.next = argv[optind]+1;
	char *p = __getopt_state.next++;
	char c = *p;
	const char *s = strchr(spec, c);
	if (!p[1]) {
		optind++;
		__getopt_state.next = 0;
	}
	if (!s || c == ':' || c == ';') {
		optopt = __getopt_state.error = c;
		if (opterr && *spec != ':')
			__getopt_msg(argv[0], ": invalid option -- '", p, 1);
		return '?';
	}
	if (s[1] != ':' && !(longopts && c == 'W' && s[1] == ';')) return c;
	if (__getopt_state.next) {
		optarg = p+1;
		optind++;
		__getopt_state.next = 0;
		return c;
	}
	if (s[1] == ':' && s[2] == ':') return c;
	if (optind < argc) {
		optarg = argv[optind++];
		return c;
	}
	optopt = __getopt_state.error = c;
	if (*spec == ':') return ':';
	if (opterr) __getopt_msg(argv[0], ": option requires an argument -- '", p, 1);
	return '?';
}

static int scan(int argc, char *const *argv, const char *spec, int posix)
{
	int r = __getopt_prepare(argc, argv, &spec, posix);
	if (r != OPTION) return r;
	return __getopt_short(argc, argv, spec, 0);
}

int getopt(int argc, char *const *argv, const char *spec)
{
	return scan(argc, argv, spec, 0);
}

static int posix_getopt(int argc, char *const *argv, const char *spec)
{
	return scan(argc, argv, spec, 1);
}

weak_alias(posix_getopt, __posix_getopt);
