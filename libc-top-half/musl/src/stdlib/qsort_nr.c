#define _BSD_SOURCE
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

typedef int (*cmpfun)(const void *, const void *);

#ifdef __wasilibc_unmodified_upstream
static int wrapper_cmp(const void *v1, const void *v2, void *cmp)
{
	return ((cmpfun)cmp)(v1, v2);
}

void qsort(void *base, size_t nel, size_t width, cmpfun cmp)
{
	__qsort_r(base, nel, width, wrapper_cmp, (void *)cmp);
}
#else
#define QSORT_CMP_PARAMS cmpfun cmp
#define QSORT_CMP_ARGS cmp
#define QSORT_CMP(a, b) cmp((a), (b))
#define QSORT_FN qsort
#include "qsort_impl.h"
#endif
