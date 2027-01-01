/* A program that includes only unistd.h. getopt.sh compiles it once for
 * each set of macros that decides whether getopt moves options ahead. */
#include <unistd.h>

int SCAN(int argc, char *const *argv, const char *spec)
{
	return getopt(argc, argv, spec);
}
