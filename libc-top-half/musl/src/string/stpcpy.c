#include <string.h>
#include <stdint.h>
#include <limits.h>

#ifdef __wasm_simd128__
#include <wasm_simd128.h>
#endif

#define ALIGN (sizeof(size_t))
#define ONES ((size_t)-1/UCHAR_MAX)
#define HIGHS (ONES * (UCHAR_MAX/2+1))
#define HASZERO(x) ((x)-ONES & ~(x) & HIGHS)

#if defined(__wasm_simd128__) && defined(__wasilibc_simd_string)
/* Copies of up to this many bytes need no loop and no memory.copy. */
#define SHORT_COPY (2*sizeof(v128_t))

/* Copy the first and the last bytes with two moves that may overlap each
 * other. Both loads come first, so strings that overlap are copied too. */
#define COPY_ENDS(type, d, s, n) do { \
	type first, last; \
	__builtin_memcpy(&first, (s), sizeof(type)); \
	__builtin_memcpy(&last, (s) + (n) - sizeof(type), sizeof(type)); \
	__builtin_memcpy((d), &first, sizeof(type)); \
	__builtin_memcpy((d) + (n) - sizeof(type), &last, sizeof(type)); \
} while (0)

/* n counts the final zero, so it is at least 1. */
static inline void copy_short(char *d, const char *s, size_t n)
{
	if (n >= sizeof(v128_t)) COPY_ENDS(v128_t, d, s, n);
	else if (n >= sizeof(uint64_t)) COPY_ENDS(uint64_t, d, s, n);
	else if (n >= sizeof(uint32_t)) COPY_ENDS(uint32_t, d, s, n);
	else if (n >= sizeof(uint16_t)) COPY_ENDS(uint16_t, d, s, n);
	else *d = 0;
}
#endif

char *__stpcpy(char *restrict d, const char *restrict s)
{
#if defined(__wasm_simd128__) && defined(__wasilibc_simd_string)
	/* strlen reads 16 bytes at a time and never past the end of memory. With
	 * the length known, the copy reads and writes only the string itself. */
	size_t n = strlen(s) + 1;
	if (n > SHORT_COPY) memcpy(d, s, n);
	else copy_short(d, s, n);
	return d + n - 1;
#else
#ifdef __GNUC__
	typedef size_t __attribute__((__may_alias__)) word;
	word *wd;
	const word *ws;
	if ((uintptr_t)s % ALIGN == (uintptr_t)d % ALIGN) {
		for (; (uintptr_t)s % ALIGN; s++, d++)
			if (!(*d=*s)) return d;
		wd=(void *)d; ws=(const void *)s;
		for (; !HASZERO(*ws); *wd++ = *ws++);
		d=(void *)wd; s=(const void *)ws;
	}
#endif
	for (; (*d=*s); s++, d++);

	return d;
#endif
}

weak_alias(__stpcpy, stpcpy);
