#define _GNU_SOURCE
#include <stdio.h>
#include <string.h>
#include "stdio_impl.h"
#include "getopt_impl.h"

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
		optopt = __getopt_state.error = 0;
		return '?';
	}
	if (name[len] && p->has_arg == no_argument) {
		if (report) diagnostic(argv[0], prefix, p->name, " doesn't allow an argument", 0, only);
		optopt = __getopt_state.error = p->val;
		return '?';
	}
	if (name[len]) optarg = name+len+1;
	else if (p->has_arg == required_argument) {
		if (optind == argc) {
			if (report) diagnostic(argv[0], prefix, p->name, " requires an argument", 0, only);
			optopt = __getopt_state.error = p->val;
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
	int r = __getopt_short(argc, argv, spec, !!opts);
	if (opts && r == 'W' && strchr(spec, 'W')[1] == ';') {
		char *name = optarg;
		optarg = 0;
		return parse(argc, argv, spec, opts, idx, 0, W_OPTION, name);
	}
	return r;
}

static int scan(int argc, char *const *argv, const char *spec,
	const struct option *opts, int *idx, int only)
{
	int r = __getopt_prepare(argc, argv, &spec, 0);
	if (r != OPTION) return r;
	char *arg = argv[optind];
	if (!opts || __getopt_state.next) return short_option(argc, argv, spec, opts, idx);
	if (arg[1] == '-') return parse(argc, argv, spec, opts, idx, only, DOUBLE_DASH, arg+2);
	if (only && (arg[2] || !strchr(spec, arg[1])))
		return parse(argc, argv, spec, opts, idx, only, SINGLE_DASH, arg+1);
	return short_option(argc, argv, spec, opts, idx);
}

int getopt_long(int argc, char *const *argv, const char *spec, const struct option *opts, int *idx)
{
	return scan(argc, argv, spec, opts, idx, 0);
}

int getopt_long_only(int argc, char *const *argv, const char *spec, const struct option *opts, int *idx)
{
	return scan(argc, argv, spec, opts, idx, 1);
}
