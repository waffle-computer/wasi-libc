#define _GNU_SOURCE
#include <getopt.h>
#include <string.h>
#include <stdlib.h>
#include "locale_impl.h"
#include "stdio_impl.h"

char *optarg;
int optind=1, opterr=1, optopt='?', __optreset;
weak_alias(__optreset, optreset);

static enum { INITIAL, STOP, RETURN, PERMUTE } order;
static int first, last, last_error;
static char *next;

enum { OPERAND = 1, OPTION = 0 };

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

static int prepare(int argc, char *const *argv, const char **spec, int posix)
{
	if (argc < 1) return -1;
	if (__optreset) optind = 0;
	if (optind < 0 || optind > argc) return -1;
	optarg = 0;
	optopt = last_error;
	char prefix = **spec;
	if (prefix == '+' || prefix == '-') (*spec)++;

	/* Only a full reset re-reads the environment and ordering prefix. */
	if (!optind || order == INITIAL) {
		if (!optind) optind = 1;
		__optreset = 0;
		next = 0;
		first = last = optind;
		if (prefix == '-') order = RETURN;
		else if (prefix == '+' || posix || getenv("POSIXLY_CORRECT")) order = STOP;
		else order = PERMUTE;
	}
	if (next) return OPTION;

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

static int read_short(int argc, char *const *argv, const char *spec, int longopts)
{
	if (!next) next = argv[optind]+1;
	char *p = next++;
	char c = *p;
	const char *s = strchr(spec, c);
	if (!p[1]) {
		optind++;
		next = 0;
	}
	if (!s || c == ':' || c == ';') {
		optopt = last_error = c;
		if (opterr && *spec != ':')
			__getopt_msg(argv[0], ": invalid option -- '", p, 1);
		return '?';
	}
	if (s[1] != ':' && !(longopts && c == 'W' && s[1] == ';')) return c;
	if (next) {
		optarg = p+1;
		optind++;
		next = 0;
		return c;
	}
	if (s[1] == ':' && s[2] == ':') return c;
	if (optind < argc) {
		optarg = argv[optind++];
		return c;
	}
	optopt = last_error = c;
	if (*spec == ':') return ':';
	if (opterr) __getopt_msg(argv[0], ": option requires an argument -- '", p, 1);
	return '?';
}

static int scan_short(int argc, char *const *argv, const char *spec, int posix)
{
	int r = prepare(argc, argv, &spec, posix);
	if (r != OPTION) return r;
	return read_short(argc, argv, spec, 0);
}

/* The three scanners share a cursor. Keep the entry points weak so a
 * program that supplies one can still link the others from this object. */
weak int getopt(int argc, char *const *argv, const char *spec)
{
	return scan_short(argc, argv, spec, 0);
}

static int posix_getopt(int argc, char *const *argv, const char *spec)
{
	return scan_short(argc, argv, spec, 1);
}

weak_alias(posix_getopt, __posix_getopt);

static int distinct(const struct option *a, const struct option *b, int only)
{
	return only || a->val != b->val || a->flag != b->flag || a->has_arg != b->has_arg;
}

/* A later exact match wins even after several ambiguous prefixes. */
static const struct option *match(const struct option *opts, const char *name,
	size_t len, int only, int *ambiguous)
{
	const struct option *first = 0;
	for (const struct option *p=opts; p->name; p++) {
		if (strncmp(p->name, name, len)) continue;
		if (!p->name[len]) {
			*ambiguous = 0;
			return p;
		}
		if (!first) first = p;
		else if (distinct(first, p, only)) *ambiguous = 1;
	}
	return first;
}

static void quoted(FILE *f, const char *prefix, const char *name)
{
	fputs(" '", f);
	fputs(prefix, f);
	fputs(name, f);
	putc('\'', f);
}

static void diagnostic(const char *prog, const char *prefix, const char *name,
	const char *suffix, const struct option *first, int only)
{
	FILE *f = stderr;
	FLOCK(f);
	fputs(prog, f);
	fputs(suffix ? ": option" : ": unrecognized option", f);
	quoted(f, prefix, name);
	if (suffix) fputs(suffix, f);
	/* Rescan only on error. No bitmap or variable-sized stack buffer. */
	if (first) {
		size_t len = strcspn(name, "=");
		for (const struct option *p=first; p->name; p++) {
			if (strncmp(p->name, name, len)) continue;
			if (p == first || distinct(first, p, only)) quoted(f, prefix, p->name);
		}
	}
	putc('\n', f);
	FUNLOCK(f);
}

enum form { DOUBLE_DASH, SINGLE_DASH, W_OPTION };
static const char *const prefixes[] = { "--", "-", "-W " };

static int short_option(int, char *const *, const char *, const struct option *, int *);

static int parse(int argc, char *const *argv, const char *spec,
	const struct option *opts, int *idx, int only, enum form form, char *name)
{
	const char *prefix = prefixes[form];
	size_t len = strcspn(name, "=");
	int ambiguous = 0, report = opterr && *spec != ':';
	const struct option *p = match(opts, name, len, only, &ambiguous);
	if (!p && form == SINGLE_DASH && strchr(spec, *name))
		return short_option(argc, argv, spec, opts, idx);
	if (form != W_OPTION) optind++;
	if (!p || ambiguous) {
		const char *suffix = ambiguous ? " is ambiguous; possibilities:" : 0;
		if (report) diagnostic(argv[0], prefix, name, suffix, p, only);
		optopt = last_error = 0;
		return '?';
	}
	if (name[len] && p->has_arg == no_argument) {
		if (report) diagnostic(argv[0], prefix, p->name, " doesn't allow an argument", 0, only);
		optopt = last_error = p->val;
		return '?';
	}
	if (name[len]) optarg = name+len+1;
	else if (p->has_arg == required_argument) {
		if (optind == argc) {
			if (report) diagnostic(argv[0], prefix, p->name, " requires an argument", 0, only);
			optopt = last_error = p->val;
			return *spec == ':' ? ':' : '?';
		}
		optarg = argv[optind++];
	}
	if (idx) *idx = p-opts;
	if (!p->flag) return p->val;
	*p->flag = p->val;
	return 0;
}

static int short_option(int argc, char *const *argv, const char *spec,
	const struct option *opts, int *idx)
{
	int r = read_short(argc, argv, spec, !!opts);
	if (opts && r == 'W' && strchr(spec, 'W')[1] == ';') {
		char *name = optarg;
		optarg = 0;
		return parse(argc, argv, spec, opts, idx, 0, W_OPTION, name);
	}
	return r;
}

static int scan_long(int argc, char *const *argv, const char *spec,
	const struct option *opts, int *idx, int only)
{
	int r = prepare(argc, argv, &spec, 0);
	if (r != OPTION) return r;
	char *arg = argv[optind];
	if (!opts || next) return short_option(argc, argv, spec, opts, idx);
	if (arg[1] == '-') return parse(argc, argv, spec, opts, idx, only, DOUBLE_DASH, arg+2);
	if (only && (arg[2] || !strchr(spec, arg[1])))
		return parse(argc, argv, spec, opts, idx, only, SINGLE_DASH, arg+1);
	return short_option(argc, argv, spec, opts, idx);
}

weak int getopt_long(int argc, char *const *argv, const char *spec, const struct option *opts, int *idx)
{
	return scan_long(argc, argv, spec, opts, idx, 0);
}

weak int getopt_long_only(int argc, char *const *argv, const char *spec, const struct option *opts, int *idx)
{
	return scan_long(argc, argv, spec, opts, idx, 1);
}
