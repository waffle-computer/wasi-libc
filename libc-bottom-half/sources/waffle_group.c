// Waffle's guest belongs to its primary group. As in a "user:x:1000:"
// group entry, the primary membership does not appear in gr_mem.

#include <errno.h>
#include <grp.h>
#include <stdint.h>
#include <string.h>
#include <unistd.h>
#include <wasi/waffle_posix.h>

static char *no_members[] = {0};

static struct group *the_group(void) {
  static struct group group;
  group = (struct group){
      .gr_name = __WAFFLE_PRINCIPAL_NAME,
      .gr_passwd = "x",
      .gr_gid = __WAFFLE_PRINCIPAL_GID,
      .gr_mem = no_members,
  };
  return &group;
}

// Copies the group into buf: the member list (one null pointer) first, for
// its alignment, then the strings.
static int the_group_r(struct group *group, char *buf, size_t size,
                       struct group **result) {
  static const char name[] = __WAFFLE_PRINCIPAL_NAME;
  static const char password[] = "x";
  size_t skip = (uintptr_t)buf % sizeof(char *);
  if (skip != 0)
    skip = sizeof(char *) - skip;
  size_t need = skip + sizeof(char *) + sizeof name + sizeof password;
  if (size < need)
    return ERANGE;
  char **members = (char **)(buf + skip);
  char *strings = (char *)(members + 1);
  members[0] = 0;
  memcpy(strings, name, sizeof name);
  memcpy(strings + sizeof name, password, sizeof password);
  *group = (struct group){
      .gr_name = strings,
      .gr_passwd = strings + sizeof name,
      .gr_gid = __WAFFLE_PRINCIPAL_GID,
      .gr_mem = members,
  };
  *result = group;
  return 0;
}

struct group *getgrgid(gid_t gid) {
  return gid == __WAFFLE_PRINCIPAL_GID ? the_group() : 0;
}

struct group *getgrnam(const char *name) {
  return strcmp(name, __WAFFLE_PRINCIPAL_NAME) == 0 ? the_group() : 0;
}

int getgrgid_r(gid_t gid, struct group *group, char *buf, size_t size,
               struct group **result) {
  *result = 0;
  if (gid != __WAFFLE_PRINCIPAL_GID)
    return 0;
  return the_group_r(group, buf, size, result);
}

int getgrnam_r(const char *name, struct group *group, char *buf, size_t size,
               struct group **result) {
  *result = 0;
  if (strcmp(name, __WAFFLE_PRINCIPAL_NAME) != 0)
    return 0;
  return the_group_r(group, buf, size, result);
}

static int enumerated;

void setgrent(void) { enumerated = 0; }
void endgrent(void) { enumerated = 0; }

struct group *getgrent(void) {
  if (enumerated)
    return 0;
  enumerated = 1;
  return the_group();
}

int getgroups(int size, gid_t list[]) {
  if (size < 0) {
    errno = EINVAL;
    return -1;
  }
  if (size > 0)
    list[0] = __WAFFLE_PRINCIPAL_GID;
  return 1;
}

// No group lists a supplementary member, so a user's list is its base group.
int getgrouplist(const char *user, gid_t group, gid_t *groups, int *ngroups) {
  (void)user;
  int room = *ngroups;
  *ngroups = 1;
  if (room < 1)
    return -1;
  groups[0] = group;
  return 1;
}

// Changing the supplementary groups needs privilege the principal lacks.
int setgroups(size_t count, const gid_t *list) {
  (void)count;
  (void)list;
  errno = EPERM;
  return -1;
}

int initgroups(const char *user, gid_t group) {
  (void)user;
  (void)group;
  errno = EPERM;
  return -1;
}
