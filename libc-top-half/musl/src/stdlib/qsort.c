#define _BSD_SOURCE
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

typedef int (*cmpfun)(const void *, const void *, void *);

#define QSORT_CMP_PARAMS cmpfun cmp, void *arg
#define QSORT_CMP_ARGS cmp, arg
#define QSORT_CMP(a, b) cmp((a), (b), arg)
#define QSORT_FN __qsort_r
#include "qsort_impl.h"

weak_alias(__qsort_r, qsort_r);
