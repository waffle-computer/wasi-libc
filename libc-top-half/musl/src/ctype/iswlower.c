#include <wctype.h>

int iswlower(wint_t wc)
{
	/* Waffle: U+00DF is lower case without an upper case letter. */
	return towupper(wc) != wc || wc == 0xdf;
}

int __iswlower_l(wint_t c, locale_t l)
{
	return iswlower(c);
}

weak_alias(__iswlower_l, iswlower_l);
