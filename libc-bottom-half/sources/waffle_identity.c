// Waffle: user identity of the single guest principal.
//
// A guest runs as one principal: uid and gid 1000, named "user", whose home
// directory is $HOME, or / when HOME is unset or not absolute. stat reports
// each inode's own owner, which need not be this principal.

#include <errno.h>
#include <pwd.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <wasi/waffle_posix.h>

uid_t getuid(void) { return __WAFFLE_PRINCIPAL_UID; }
uid_t geteuid(void) { return __WAFFLE_PRINCIPAL_UID; }
gid_t getgid(void) { return __WAFFLE_PRINCIPAL_GID; }
gid_t getegid(void) { return __WAFFLE_PRINCIPAL_GID; }
char *getlogin(void) { return __WAFFLE_PRINCIPAL_NAME; }

static const char *home(void) {
  const char *value = getenv("HOME");
  return value && value[0] == '/' ? value : "/";
}

// The principal's strings, in the order the reentrant calls store them.
enum {
  FIELD_NAME,
  FIELD_PASSWD,
  FIELD_GECOS,
  FIELD_DIR,
  FIELD_SHELL,
  FIELDS
};

static void strings(const char *fields[FIELDS]) {
  fields[FIELD_NAME] = __WAFFLE_PRINCIPAL_NAME;
  fields[FIELD_PASSWD] = "x";
  fields[FIELD_GECOS] = "";
  fields[FIELD_DIR] = home();
  fields[FIELD_SHELL] = "/bin/sh";
}

static void fill(struct passwd *pw, char *fields[FIELDS]) {
  *pw = (struct passwd){
      .pw_name = fields[FIELD_NAME],
      .pw_passwd = fields[FIELD_PASSWD],
      .pw_uid = __WAFFLE_PRINCIPAL_UID,
      .pw_gid = __WAFFLE_PRINCIPAL_GID,
      .pw_gecos = fields[FIELD_GECOS],
      .pw_dir = fields[FIELD_DIR],
      .pw_shell = fields[FIELD_SHELL],
  };
}

static struct passwd *principal(void) {
  static struct passwd pw;
  const char *fields[FIELDS];
  strings(fields);
  fill(&pw, (char **)fields);
  return &pw;
}

// Every string of the entry lives in the caller's buffer, or the call fails
// with ERANGE.
static int principal_r(struct passwd *pw, char *buf, size_t size,
                       struct passwd **result) {
  const char *fields[FIELDS];
  char *copies[FIELDS];
  size_t used = 0;
  strings(fields);
  *result = NULL;
  for (int i = 0; i < FIELDS; i++) {
    size_t length = strlen(fields[i]) + 1;
    if (size - used < length)
      return ERANGE;
    copies[i] = memcpy(buf + used, fields[i], length);
    used += length;
  }
  fill(pw, copies);
  *result = pw;
  return 0;
}

struct passwd *getpwuid(uid_t uid) {
  return uid == __WAFFLE_PRINCIPAL_UID ? principal() : NULL;
}

struct passwd *getpwnam(const char *name) {
  return strcmp(name, __WAFFLE_PRINCIPAL_NAME) == 0 ? principal() : NULL;
}

int getpwuid_r(uid_t uid, struct passwd *pw, char *buf, size_t size,
               struct passwd **result) {
  *result = NULL;
  return uid == __WAFFLE_PRINCIPAL_UID ? principal_r(pw, buf, size, result) : 0;
}

int getpwnam_r(const char *name, struct passwd *pw, char *buf, size_t size,
               struct passwd **result) {
  *result = NULL;
  return strcmp(name, __WAFFLE_PRINCIPAL_NAME) == 0
             ? principal_r(pw, buf, size, result)
             : 0;
}

static int enumerated;

void setpwent(void) { enumerated = 0; }
void endpwent(void) { enumerated = 0; }

struct passwd *getpwent(void) {
  if (enumerated)
    return NULL;
  enumerated = 1;
  return principal();
}

static int keep_identity(int allowed) {
  if (allowed)
    return 0;
  errno = EPERM;
  return -1;
}

int setuid(uid_t uid) { return keep_identity(uid == __WAFFLE_PRINCIPAL_UID); }
int seteuid(uid_t uid) { return keep_identity(uid == __WAFFLE_PRINCIPAL_UID); }
int setgid(gid_t gid) { return keep_identity(gid == __WAFFLE_PRINCIPAL_GID); }
int setegid(gid_t gid) { return keep_identity(gid == __WAFFLE_PRINCIPAL_GID); }

int setreuid(uid_t r, uid_t e) {
  return keep_identity((r == (uid_t)-1 || r == __WAFFLE_PRINCIPAL_UID) &&
                       (e == (uid_t)-1 || e == __WAFFLE_PRINCIPAL_UID));
}

int setregid(gid_t r, gid_t e) {
  return keep_identity((r == (gid_t)-1 || r == __WAFFLE_PRINCIPAL_GID) &&
                       (e == (gid_t)-1 || e == __WAFFLE_PRINCIPAL_GID));
}
