// What iconv does with a character that the target encoding doesn't have, for every pair of encodings.
// Linux prints the same: cc scripts/iconv-missing.c.
#include <errno.h>
#include <iconv.h>
#include <stdio.h>
#include <string.h>

enum { ROOM = 64, SPARE = 4 };

// The encodings that can lack a character.
static const char *const targets[] = {
    "US-ASCII",    "ISO-8859-1",  "ISO-8859-2",  "ISO-8859-3",  "ISO-8859-4",  "ISO-8859-5",  "ISO-8859-6",
    "ISO-8859-7",  "ISO-8859-8",  "ISO-8859-9",  "ISO-8859-10", "ISO-8859-11", "ISO-8859-13", "ISO-8859-14",
    "ISO-8859-15", "ISO-8859-16", "TIS-620",     "CP1250",      "CP1251",      "CP1252",      "CP1253",
    "CP1254",      "CP1255",      "CP1256",      "CP1257",      "CP1258",      "KOI8-R",      "KOI8-U",
    "CP437",       "CP850",       "CP858",       "CP866",       "IBM1047",     "SHIFT_JIS",   "CP932",
    "EUC-JP",      "ISO-2022-JP", "UCS-2BE",     "UCS-2LE",
};
static const char *const complete[] = {"UTF-8", "UTF-16BE", "UTF-16LE", "UTF-32BE", "UTF-32LE", "WCHAR_T"};
static const char *const letters[] = {"é", "€", "Я", "ع", "あ", "中", "😀"};

// Written out, because iconv can't write the first five here and Linux writes the last in its own way.
static const struct { const char *encoding, *first, *second; } written[] = {
    {"GB18030", "\xa4\xa2", "\xd6\xd0"}, {"GBK", "\xa4\xa2", "\xd6\xd0"}, {"GB2312", "\xa4\xa2", "\xd6\xd0"},
    {"BIG5", "\xa4\x40", "\xa4\xa4"},    {"EUC-KR", "\xaa\xa2", "\xf1\xe9"},
    {"ISO-2022-JP", "\33$B$\"\33(B", "\33$BCf\33(B"},
};
#define COUNT(list) (sizeof(list) / sizeof(list)[0])

struct text { char bytes[ROOM]; size_t size; };

// Returns 0 if the encoding doesn't have all of the text.
static int encode(const char *to, const char *from, struct text text, struct text *result) {
  iconv_t cd = iconv_open(to, from);
  if (cd == (iconv_t)-1) return 0;
  char *in = text.bytes, *out = result->bytes;
  size_t left = text.size, room = ROOM;
  size_t status = iconv(cd, &in, &left, &out, &room);
  iconv_close(cd);
  result->size = ROOM - room;
  return status == 0;
}

static struct text join(const char *before, const char *letter, const char *after) {
  struct text text = {0};
  text.size = snprintf(text.bytes, ROOM, "%s%s%s", before, letter, after);
  return text;
}

// Converts twice with the same descriptor, as a program does that tries again.
static void convert(const char *to, const char *from, struct text text, size_t room) {
  iconv_t cd = iconv_open(to, from);
  char out[ROOM] = {0}, *in = text.bytes, *next = out;
  size_t left = text.size, start = room;
  printf(" %zu", room);
  for (int i = 0; i < 2; i++) {
    errno = 0;
    size_t status = iconv(cd, &in, &left, &next, &room);
    printf(":%s%s in %td/%zu out %td/%zu", status == (size_t)-1 ? "-1" : status ? "+" : "0",
           errno == EILSEQ ? " EILSEQ" : errno == E2BIG ? " E2BIG" : errno ? " ?" : "", in - text.bytes, left,
           next - out, start - room);
  }
  putchar(' ');
  for (char *byte = out; byte < next; byte++) printf("%02x", (unsigned char)*byte);
  iconv_close(cd);
}

static const char *const places[][2] = {{"", "ab"}, {"a", "b"}, {"ab", ""}};

static void check(const char *to, const char *from, const char *letter, const struct text texts[]) {
  struct text ignored;
  for (size_t i = 0; i < COUNT(places); i++) {
    printf("%s from %s, %s%s%s:", to, from, places[i][0], letter, places[i][1]);
    if (encode(to, from, texts[i], &ignored)) { puts(" has it"); return; }
    encode(to, "UTF-8", join(places[i][0], "", ""), &ignored);
    for (size_t spare = 0; spare <= SPARE; spare++) convert(to, from, texts[i], ignored.size + spare);
    putchar('\n');
  }
}

// Linux has é in EUC-JP, and reads it from CP1258 as a letter that may still get an accent.
static int differs(const char *encoding, const char *letter) {
  return !strcmp(letter, "é") && (!strcmp(encoding, "EUC-JP") || !strcmp(encoding, "CP1258"));
}

static void check_letter(const char *to, const char *from, const char *letter) {
  struct text texts[COUNT(places)];
  if (differs(to, letter) || differs(from, letter)) return;
  for (size_t i = 0; i < COUNT(places); i++)
    if (!encode(from, "UTF-8", join(places[i][0], letter, places[i][1]), &texts[i])) return;
  check(to, from, letter, texts);
}

static void check_letters(const char *to, const char *from) {
  if (!strcmp(from, "ISO-2022-JP")) return;
  for (size_t i = 0; i < COUNT(letters); i++) check_letter(to, from, letters[i]);
}

static void check_written(const char *to, const char *from, const char *letter, const char *bytes) {
  struct text texts[COUNT(places)];
  for (size_t i = 0; i < COUNT(places); i++) texts[i] = join(places[i][0], bytes, places[i][1]);
  check(to, from, letter, texts);
}

// Big5-HKSCS has four letters that are two characters in Unicode, and EUC-JP lacks the second one. With a byte left
// after the A the buffer is full, and the letter is still whole in the input.
static void check_pairs(void) {
  static const char *const pairs[] = {"\x88\x62", "\x88\x64", "\x88\xa3", "\x88\xa5"};
  enum { BEFORE = 1, ONE_BYTE_LEFT = 2 };
  for (size_t i = 0; i < COUNT(pairs); i++) {
    struct text text = join("A", pairs[i], "Z"), rest = join("", pairs[i], "Z"), result = {0};
    char out[ROOM], *in = text.bytes, *next = out;
    size_t left = text.size, room = ONE_BYTE_LEFT;
    printf("EUC-JP from BIG5-HKSCS, pair %zu:", i);
    convert("EUC-JP", "BIG5-HKSCS", text, ONE_BYTE_LEFT);

    iconv_t cd = iconv_open("EUC-JP", "BIG5-HKSCS");
    iconv(cd, &in, &left, &next, &room);
    int whole = in == text.bytes + BEFORE && left == rest.size && !memcmp(in, rest.bytes, left);
    room = ROOM - BEFORE;
    errno = 0;
    size_t status = iconv(cd, &in, &left, &next, &room);
    iconv_close(cd);
    printf(" %s, then %s", whole ? "whole" : "broken", status == (size_t)-1 && errno == EILSEQ ? "EILSEQ" : "?");
    printf(", as UTF-8 %s", encode("UTF-8", "BIG5-HKSCS", rest, &result) ? "" : "refused ");
    printf("%.*s\n", (int)result.size, result.bytes);
  }
}

int main(void) {
  check_pairs();
  for (size_t to = 0; to < COUNT(targets); to++) {
    for (size_t i = 0; i < COUNT(targets); i++) check_letters(targets[to], targets[i]);
    for (size_t i = 0; i < COUNT(complete); i++) check_letters(targets[to], complete[i]);
    for (size_t i = 0; i < COUNT(written); i++) {
      check_written(targets[to], written[i].encoding, "first", written[i].first);
      check_written(targets[to], written[i].encoding, "second", written[i].second);
    }
  }
}
