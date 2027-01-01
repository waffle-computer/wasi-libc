// All of CP932 in both directions: every text of one and two bytes, and every character. Then the same texts between
// CP932 and Shift JIS, which have different characters for some codes.
// Linux prints the same: cc scripts/iconv-cp932.c.
#include <errno.h>
#include <iconv.h>
#include <stdint.h>
#include <stdio.h>

enum { LEAD_BYTES = 256, TRAIL_BYTES = 256, LAST_CHARACTER = 0x10ffff, WIDEST_CODE = 2, TEXT = 16 };

static const char *const names[] = {"CP932", "cp932", "Windows-31J", "MS932"};

static const char *name_of(int error) {
  if (error == EILSEQ) return "EILSEQ";
  if (error == E2BIG) return "E2BIG";
  return error == EINVAL ? "EINVAL" : "?";
}

// Prints nothing for a text that is refused at its first byte.
static void convert(iconv_t cd, const char *label, unsigned code, void *text, size_t left, size_t room) {
  char *in = text, *next, out[TEXT];
  size_t start = room;
  next = out;
  errno = 0;
  iconv(cd, NULL, NULL, NULL, NULL);
  size_t size = left, status = iconv(cd, &in, &left, &next, &room);
  if (status == (size_t)-1 && errno == EILSEQ && left == size) return;
  printf("%s %04x room %zu: ", label, code, start);
  if (status == (size_t)-1) printf("%s ", name_of(errno));
  else printf("%zu ", status);
  printf("left %zu ", left);
  for (char *byte = out; byte < next; byte++) printf("%02x", (unsigned char)*byte);
  putchar('\n');
}

static void read_all(const char *to, const char *from) {
  printf("%s from %s\n", to, from);
  iconv_t cd = iconv_open(to, from);
  for (unsigned lead = 0; lead < LEAD_BYTES; lead++) {
    unsigned char text[] = {lead, 0};
    convert(cd, "byte", lead, text, 1, TEXT);
    for (unsigned trail = 0; trail < TRAIL_BYTES; trail++) {
      text[1] = trail;
      convert(cd, "bytes", lead << 8 | trail, text, sizeof text, TEXT);
    }
  }
  iconv_close(cd);
}

// Linux drops the invisible tag characters without an error. They are missing here, as in every other encoding.
static int is_tag(uint32_t character) { return character >= 0xe0000 && character <= 0xe007f; }

static void write_all(void) {
  iconv_t cd = iconv_open("CP932", "UTF-32LE");
  for (uint32_t character = 0; character <= LAST_CHARACTER; character++) {
    if (is_tag(character)) continue;
    for (size_t room = 0; room <= WIDEST_CODE; room++) convert(cd, "U+", character, &character, sizeof character, room);
  }
  iconv_close(cd);
}

int main(void) {
  for (size_t i = 0; i < sizeof names / sizeof names[0]; i++) {
    iconv_t cd = iconv_open("UTF-8", names[i]);
    printf("%s: %s\n", names[i], cd == (iconv_t)-1 ? "refused" : "known");
    if (cd == (iconv_t)-1) return 1;
    convert(cd, names[i], 0x8740, (char[]){"\x87\x40"}, 2, TEXT);
    iconv_close(cd);
  }
  read_all("UTF-32LE", "CP932");
  write_all();
  read_all("SHIFT_JIS", "CP932");
  read_all("CP932", "SHIFT_JIS");
}
