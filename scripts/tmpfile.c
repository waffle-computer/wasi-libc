// tmpfile() returns an open, unnamed file: it reads, writes and seeks, and
// leaves nothing behind in the temporary directory.
#define _GNU_SOURCE
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void check(int ok, const char *what) {
  if (ok) return;
  fprintf(stderr, "FAIL: %s\n", what);
  exit(1);
}

static int entries(const char *dir) {
  DIR *d = opendir(dir);
  check(d != NULL, "opendir");
  int n = 0;
  for (struct dirent *e; (e = readdir(d));)
    n += strcmp(e->d_name, ".") && strcmp(e->d_name, "..");
  closedir(d);
  return n;
}

int main(void) {
  const char *dir = P_tmpdir;
  check(!strcmp(dir, "/tmp"), "P_tmpdir");
  int before = entries(dir);
  FILE *a = tmpfile();
  FILE *b = tmpfile();
  check(a && b && a != b, "tmpfile");
  check(entries(dir) == before, "tmpfile left a name in the directory");

  check(fputs("hello, tmpfile", a) >= 0 && fputs("other", b) >= 0, "write");
  check(fseek(a, 7, SEEK_SET) == 0, "fseek");
  char buf[32] = {0};
  check(fread(buf, 1, 7, a) == 7 && !strcmp(buf, "tmpfile"), "read after seek");
  check(fseek(a, 0, SEEK_SET) == 0 && fputs("HELLO", a) >= 0, "overwrite");
  rewind(a);
  memset(buf, 0, sizeof buf);
  check(fread(buf, 1, sizeof buf - 1, a) == 14 && !strcmp(buf, "HELLO, tmpfile"), "reread");
  check(fseek(a, 0, SEEK_END) == 0 && ftell(a) == 14, "size");
  rewind(b);
  memset(buf, 0, sizeof buf);
  check(fread(buf, 1, sizeof buf - 1, b) == 5 && !strcmp(buf, "other"), "second file");

  check(fclose(a) == 0 && fclose(b) == 0, "fclose");
  check(entries(dir) == before, "directory changed after fclose");
  puts("tmpfile ok");
  return 0;
}
