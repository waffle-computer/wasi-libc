// The case of ß and ẞ, for sharp-s.sh. Linux prints the same: cc scripts/sharp-s.c.
#define _GNU_SOURCE
#include <locale.h>
#include <stdio.h>
#include <wchar.h>
#include <wctype.h>

static void print_case(wint_t letter, locale_t locale) {
  printf("%04X: upper %04X %04X, lower %04X %04X, is upper %d %d, is lower %d %d\n", letter,
         towupper(letter), towupper_l(letter, locale), towlower(letter), towlower_l(letter, locale),
         !!iswupper(letter), !!iswupper_l(letter, locale), !!iswlower(letter), !!iswlower_l(letter, locale));
}

int main(void) {
  locale_t locale = newlocale(LC_ALL_MASK, "C.UTF-8", 0);
  if (!locale || !setlocale(LC_ALL, "C.UTF-8")) return 1;
  print_case(L'ß', locale);
  print_case(L'ẞ', locale);
  // Neighbours in the table, and letters of other kinds.
  for (const wchar_t *letter = L"àÞþÿŸµǅаАaA1"; *letter; letter++) print_case(*letter, locale);
}
