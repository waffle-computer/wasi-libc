#define _GNU_SOURCE
#include <getopt.h>
#include <stdio.h>
#include <stdlib.h>

static int flag;
static const struct option options[] = {
	{"alpha", no_argument, NULL, 'a'},
	{"alpine", no_argument, NULL, 'p'},
	{"alphabet", no_argument, NULL, 'a'},
	{"output", required_argument, NULL, 'o'},
	{"color", optional_argument, NULL, 'c'},
	{"colour", optional_argument, NULL, 'c'},
	{"flag", no_argument, &flag, 42},
	{0}
};

enum api { SHORT, LONG, ONLY, POSIX_SHORT, XOPEN_SHORT, DEFAULT_SHORT };
int posix_option(int, char *const *, const char *);
int xopen_option(int, char *const *, const char *);
int default_option(int, char *const *, const char *);

static int next(enum api api, int argc, char **argv, const char *spec, int *index)
{
	if (api == POSIX_SHORT) return posix_option(argc, argv, spec);
	if (api == XOPEN_SHORT) return xopen_option(argc, argv, spec);
	if (api == DEFAULT_SHORT) return default_option(argc, argv, spec);
	if (api == SHORT) return getopt(argc, argv, spec);
	if (api == LONG) return getopt_long(argc, argv, spec, options, index);
	return getopt_long_only(argc, argv, spec, options, index);
}

/* Record even intermediate argv order and the state visible at EOF. */
static void scan(enum api api, const char *spec, int reset, char **argv)
{
	int argc = 0, index = -1, c;
	optopt = 999;
	while (argv[argc]) argc++;
	optind = reset;
	flag = 0;
	printf("api=%d spec=%s reset=%d posix=%d errors=%d\n",
		api, spec, reset, !!getenv("POSIXLY_CORRECT"), opterr);
	do {
		c = next(api, argc, argv, spec, &index);
		printf("%d %d %d %s %d %d", c, optind, optopt,
			optarg ? optarg : "(null)", index, flag);
		for (int i=1; i<argc; i++) printf(" [%s]", argv[i]);
		putchar('\n');
	} while (c != -1);
}

#define RUN(api, spec, ...) scan(api, spec, 0, (char *[]){"test", __VA_ARGS__, NULL})
#define MIXED "s/a/b/", "file", "-na", "-", "more", "-o", "out", "--", "-n"

static void order(enum api api)
{
	unsetenv("POSIXLY_CORRECT");
	RUN(api, "nao:", MIXED);
	RUN(api, "+nao:", MIXED);
	RUN(api, "-nao:", MIXED);
	RUN(api, "nao:", "one", "-na", "-oARG", "two", "--", "three");
	RUN(api, "nao:", "one", "-n", "two", "-a", "-o", "--", "end");
	setenv("POSIXLY_CORRECT", "1", 1);
	scan(api, "+n", 1, (char *[]){"test", "file", "-n", NULL});
	RUN(api, "nao:", MIXED);
	RUN(api, "-nao:", MIXED);
	setenv("POSIXLY_CORRECT", "", 1);
	RUN(api, "nao:", "-n", "file", "-a");
	unsetenv("POSIXLY_CORRECT");
	scan(api, "-n", 1, (char *[]){"test", "file", "-n", NULL});
	RUN(api, "n", "file", "-n");
}

static void errors(enum api api, const char *spec)
{
	RUN(api, spec, "-ax", "-:", "-;", "-o");
	if (api == SHORT) return;
	RUN(api, spec, "--unknown=1", "--al=x", "--alph=x", "--out");
}

int main(void)
{
	printf("initial %d %d %d\n", optind, opterr, optopt);
	for (enum api api=SHORT; api<=ONLY; api++) {
		order(api);
		RUN(api, "aco::", "-oa", "-ac", "-o", "b", "-o=");
		errors(api, "ao:");
		errors(api, "+:ao:");
		opterr = 0;
		errors(api, "ao:");
		opterr = 1;
		if (api == SHORT) continue;
		RUN(api, "a", "file", "--alpha", "--flag", "--out", "arg",
			"--col", "blue", "--color=", "--colo=green", "--out=x");
		RUN(api, "W;", "x", "-W", "out", "arg", "-Wcolor=red", "-Wal", "-W");
	}
	RUN(ONLY, "ac:", "-a", "-al", "-alp", "-alpha", "-ax", "-z",
		"-color", "-c=arg", "-cVALUE", "-out", "value", "-output");
	RUN(SHORT, "a", "--a", "--", "-a");
	for (enum api api=POSIX_SHORT; api<=DEFAULT_SHORT; api++) {
		RUN(api, "nao:", MIXED);
		RUN(api, "-nao:", MIXED);
	}
	RUN(LONG, "n", "--alpha", "--alph", "--al", "--alpine");
	RUN(ONLY, "aW;", "-aWout", "value", "-W", "alpha");
	RUN(LONG, "o:", "s/a/b/", "file", "-o");
	RUN(SHORT, "a", "-a", "-b", "-a");
	return 0;
}
