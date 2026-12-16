// One long double conversion per mode, in the printf and scanf families. Linked
// with -lc-printscan-long-double it prints the converted values; without it,
// libc writes its diagnostic to stderr and aborts at the conversion. No mode
// prints anything before its conversion.
#include <stdio.h>
#include <string.h>
#include <wchar.h>

#define BUFFER_CHARS 64
// Every mode prints this value or reads it back.
#define PRINTED 1.5L
#define SCANNED_TEXT "2.5"

static int print_all(void) {
  long double value = PRINTED;
  return printf("printf [%Lf %Le %Lg %La]\n", value, value, value, value) < 0;
}

static int print_to_buffer(void) {
  char buffer[BUFFER_CHARS];
  if (snprintf(buffer, sizeof buffer, "%Le", PRINTED) < 0)
    return 1;
  return printf("snprintf [%s]\n", buffer) < 0;
}

static int print_wide(void) {
  wchar_t buffer[BUFFER_CHARS];
  if (swprintf(buffer, BUFFER_CHARS, L"%Lg", PRINTED) < 0)
    return 1;
  return printf("swprintf [%ls]\n", buffer) < 0;
}

static int scan(void) {
  long double value = 0;
  if (sscanf(SCANNED_TEXT, "%Lf", &value) != 1)
    return 1;
  return printf("sscanf [%.1f]\n", (double)value) < 0;
}

static int scan_wide(void) {
  long double value = 0;
  if (swscanf(L"" SCANNED_TEXT, L"%Lf", &value) != 1)
    return 1;
  return printf("swscanf [%.1f]\n", (double)value) < 0;
}

int main(int argc, char **argv) {
  static const struct {
    const char *name;
    int (*run)(void);
  } modes[] = {{"printf", print_all},
               {"snprintf", print_to_buffer},
               {"swprintf", print_wide},
               {"sscanf", scan},
               {"swscanf", scan_wide}};
  if (argc != 2)
    return 2;
  for (size_t i = 0; i < sizeof modes / sizeof modes[0]; i++) {
    if (strcmp(argv[1], modes[i].name) == 0)
      return modes[i].run();
  }
  return 2;
}
