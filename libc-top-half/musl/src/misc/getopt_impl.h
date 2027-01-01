#include <getopt.h>

struct getopt_state {
	char *next;
	int error;
};

extern hidden struct getopt_state __getopt_state;
enum { OPERAND = 1, OPTION = 0 };

hidden int __getopt_prepare(int, char *const *, const char **, int);
hidden int __getopt_short(int, char *const *, const char *, int);
