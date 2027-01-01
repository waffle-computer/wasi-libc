// The case of ß and ẞ, for sharp-s.sh. Linux prints the same: cc scripts/sharp-s.c.
#define _GNU_SOURCE
#include <fnmatch.h>
#include <locale.h>
#include <regex.h>
#include <stdio.h>
#include <wchar.h>
#include <wctype.h>

static void print_case(wint_t letter, locale_t locale) {
  printf("%04X: upper %04X %04X, lower %04X %04X, is upper %d %d, is lower %d %d\n", letter,
         towupper(letter), towupper_l(letter, locale), towlower(letter), towlower_l(letter, locale),
         !!iswupper(letter), !!iswupper_l(letter, locale), !!iswlower(letter), !!iswlower_l(letter, locale));
}

// ß and ẞ match each other when case is ignored.
static void print_matches(const char *text) {
  static const char *const patterns[] = {"ß", "ẞ", "[ß]", "[ẞ]", "[^ß]", "[^ẞ]", "[xß]", "[xẞ]", "[^xß]", "[^xẞ]"};
  for (size_t i = 0; i < sizeof patterns / sizeof *patterns; i++)
    printf("fnmatch %s %s: %d %d\n", patterns[i], text, !fnmatch(patterns[i], text, 0),
           !fnmatch(patterns[i], text, FNM_CASEFOLD));
}

static void print_class(const char *class, const char *text) {
  regex_t pattern;
  if (regcomp(&pattern, class, REG_ICASE | REG_NOSUB)) return;
  printf("regexec %s %s: %d\n", class, text, !regexec(&pattern, text, 0, NULL, 0));
  regfree(&pattern);
}

int main(void) {
  locale_t locale = newlocale(LC_ALL_MASK, "C.UTF-8", 0);
  if (!locale || !setlocale(LC_ALL, "C.UTF-8")) return 1;
  print_case(L'ß', locale);
  print_case(L'ẞ', locale);
  // Neighbours in the table, and letters of other kinds.
  for (const wchar_t *letter = L"àÞþÿŸµǅаАaA1"; *letter; letter++) print_case(*letter, locale);

  print_matches("ß");
  print_matches("ẞ");
  print_class("[[:upper:]]", "ß");
  print_class("[[:lower:]]", "ß");
  print_class("[[:upper:]]", "ẞ");
  print_class("[[:lower:]]", "ẞ");
}
