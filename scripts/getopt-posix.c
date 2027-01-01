/* Including only unistd.h in a POSIX translation unit selects the
 * non-permuting entry point, even without POSIXLY_CORRECT. */
#define _POSIX_C_SOURCE 200809L
#include <unistd.h>

int posix_option(int argc, char *const *argv, const char *spec)
{
	return getopt(argc, argv, spec);
}
