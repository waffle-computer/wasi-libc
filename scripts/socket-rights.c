// Exercise the installed socket object with controlled runtime_net replies.
#define _GNU_SOURCE
#include <sys/socket.h>
#include <sys/types.h>
#include <sys/un.h>

#include <assert.h>
#include <errno.h>
#include <stdint.h>
#include <string.h>

_Static_assert(sizeof(struct ucred) == 12 && SO_PEERCRED == 17, "credentials");
_Static_assert(sizeof(struct cmsghdr) == 12 && SCM_RIGHTS == 1, "rights");
_Static_assert(CMSG_LEN(1) == 13 && CMSG_SPACE(1) == 16 && CMSG_ALIGN(5) == 8,
               "wasm32 alignment");
_Static_assert(MSG_CTRUNC == 8 && MSG_CMSG_CLOEXEC == 0x40000000, "flags");

enum { SOCKET_FD = 4, MAX_FDS = 253 };
static const unsigned char address[] = {AF_UNIX, 'a'};
static int deferred, interrupt_once, calls;
static uint32_t expected_count, available;

void __waffle_signal_defer_enter(void) {
  assert(!deferred);
  deferred = 1;
}

int __waffle_signal_defer_exit(void) {
  assert(deferred);
  deferred = 0;
  return 1;
}

uint32_t __wrap___waffle_rn_sendmsg(uint32_t fd, const void *buf, uint32_t len,
                                    uint32_t flags, const void *addr,
                                    uint32_t addr_len, const int32_t *fds,
                                    uint32_t count, uint32_t *written) {
  calls++;
  assert(deferred && fd == SOCKET_FD && flags == MSG_NOSIGNAL);
  assert(count == expected_count);
  for (uint32_t i = 0; i < count; ++i)
    assert(fds[i] == 10 + (int)i);
  if (addr) {
    assert(addr_len == sizeof(address) && !memcmp(addr, address, addr_len));
    assert(len == 4 && !memcmp(buf, "abcd", len));
  } else {
    assert(!addr_len && !len);
  }
  if (interrupt_once) {
    interrupt_once = 0;
    return EINTR;
  }
  *written = len / 2;
  return 0;
}

uint32_t __wrap___waffle_rn_recvmsg(uint32_t fd, void *buf, uint32_t len,
                                    uint32_t flags, void *addr,
                                    uint32_t *addr_len, int32_t *fds,
                                    uint32_t cap, uint32_t *read_len,
                                    uint32_t *out_flags, uint32_t *count) {
  calls++;
  assert(deferred && fd == SOCKET_FD && flags == MSG_CMSG_CLOEXEC);
  assert(cap == expected_count);
  if (interrupt_once) {
    interrupt_once = 0;
    return EINTR;
  }
  *count = available < cap ? available : cap;
  *out_flags = available > cap ? MSG_CTRUNC : 0;
  for (uint32_t i = 0; i < *count; ++i)
    fds[i] = 20 + (int)i;
  *read_len = len;
  if (len == 4) {
    memcpy(buf, "abcd", len);
    assert(*addr_len >= sizeof(address));
    memcpy(addr, address, sizeof(address));
    *addr_len = sizeof(address);
    *out_flags |= MSG_TRUNC;
    *read_len = 9;
    return 0;
  }
  *addr_len = 0;
  return 0;
}

uint32_t __wrap___waffle_rn_getsockopt(uint32_t fd, int32_t level, int32_t opt,
                                       void *val, uint32_t *len) {
  const struct ucred peer = {.pid = 101, .uid = 102, .gid = 103};
  assert(fd == SOCKET_FD && level == 1 && opt == 17);
  uint32_t copy_len = *len < sizeof(peer) ? *len : sizeof(peer);
  if (copy_len > 0)
    memcpy(val, &peer, copy_len);
  *len = copy_len;
  return 0;
}

uint32_t __wrap___waffle_rn_setsockopt(uint32_t fd, int32_t level, int32_t opt,
                                       const void *val, uint32_t len) {
  calls++;
  assert(fd == SOCKET_FD && level == 1 && opt == 17 && val != NULL &&
         len == sizeof(struct ucred));
  return ENOPROTOOPT;
}

static void credentials(void) {
  struct ucred peer;
  socklen_t len = sizeof(peer);
  assert(!getsockopt(SOCKET_FD, SOL_SOCKET, SO_PEERCRED, &peer, &len));
  assert(len == sizeof(peer) && peer.pid == 101 && peer.uid == 102 &&
         peer.gid == 103);
  len = sizeof(peer.pid);
  peer.pid = peer.uid = 0;
  assert(!getsockopt(SOCKET_FD, SOL_SOCKET, SO_PEERCRED, &peer, &len));
  assert(len == sizeof(peer.pid) && peer.pid == 101 && !peer.uid);
  calls = 0;
  assert(setsockopt(SOCKET_FD, SOL_SOCKET, SO_PEERCRED, NULL, 1) == -1);
  assert(errno == EFAULT && !calls);
  assert(setsockopt(SOCKET_FD, SOL_SOCKET, SO_PEERCRED, &peer, sizeof(peer)) ==
         -1);
  assert(errno == ENOPROTOOPT && calls == 1);
  calls = 0;
}

static void reject(struct msghdr *msg, int error) {
  assert(sendmsg(SOCKET_FD, msg, 0) == -1 && errno == error);
  if (error == EFAULT)
    assert(recvmsg(SOCKET_FD, msg, 0) == -1 && errno == error);
  assert(!calls);
}

static void invalid_control(void) {
  struct msghdr msg = {.msg_controllen = CMSG_LEN(0)};
  reject(&msg, EFAULT);
  msg.msg_control = (void *)(UINTPTR_MAX - 1);
  reject(&msg, EFAULT);

  struct cmsghdr pair[2] = {{CMSG_LEN(0), SOL_SOCKET, SCM_RIGHTS}};
  msg.msg_control = pair;
  msg.msg_controllen = sizeof(pair[0]) - 1;
  assert(!CMSG_FIRSTHDR(&msg));
  reject(&msg, EINVAL);
  msg.msg_controllen = sizeof(pair);
  assert(CMSG_NXTHDR(&msg, pair) == pair + 1);
  assert(!CMSG_NXTHDR(&msg, pair + 1));
  reject(&msg, EINVAL); // The last header fits exactly but has zero cmsg_len.
  msg.msg_controllen--;
  assert(!CMSG_NXTHDR(&msg, pair));
  pair[0].cmsg_len = UINT32_MAX;
  assert(!CMSG_NXTHDR(&msg, pair));
  reject(&msg, EINVAL);
  pair[0].cmsg_len = 0;
  assert(!CMSG_NXTHDR(&msg, pair));
  reject(&msg, EINVAL);
  pair[0].cmsg_len = CMSG_LEN(1);
  reject(&msg, EINVAL);
  pair[0].cmsg_len = CMSG_LEN(0);
  pair[0].cmsg_level = SOL_TCP;
  reject(&msg, EINVAL);
  pair[0].cmsg_level = SOL_SOCKET;
  pair[0].cmsg_type = 0;
  reject(&msg, EINVAL);
}

static void sending(void) {
  _Alignas(struct cmsghdr) unsigned char
      control[CMSG_SPACE(sizeof(int)) + CMSG_SPACE(MAX_FDS * sizeof(int))];
  struct msghdr msg = {.msg_control = control,
                       .msg_controllen = sizeof(control)};
  struct cmsghdr *first = CMSG_FIRSTHDR(&msg);
  *first = (struct cmsghdr){CMSG_LEN(sizeof(int)), SOL_SOCKET, SCM_RIGHTS};
  struct cmsghdr *second = CMSG_NXTHDR(&msg, first);
  assert(second);
  *second =
      (struct cmsghdr){CMSG_LEN(MAX_FDS * sizeof(int)), SOL_SOCKET, SCM_RIGHTS};
  memset(CMSG_DATA(first), 0, sizeof(int));
  reject(&msg, EINVAL);
  int fds[MAX_FDS];
  for (int i = 0; i < MAX_FDS; ++i)
    fds[i] = i + 10;
  memcpy(CMSG_DATA(first), fds, sizeof(int));
  second->cmsg_len -= sizeof(int);
  msg.msg_controllen -= sizeof(int);
  memcpy(CMSG_DATA(second), fds + 1, sizeof(fds) - sizeof(int));
  expected_count = MAX_FDS;
  struct sockaddr_un name = {.sun_family = AF_UNIX, .sun_path = "a"};
  struct iovec iov[] = {{"ab", 2}, {"cd", 2}};
  msg.msg_name = &name;
  msg.msg_namelen = sizeof(name);
  msg.msg_iov = iov;
  msg.msg_iovlen = 2;
  interrupt_once = 1;
  assert(sendmsg(SOCKET_FD, &msg, MSG_NOSIGNAL) == 2);
  assert(calls == 2 && !deferred);
  expected_count = 0;
  msg.msg_controllen = 0;
  msg.msg_iovlen = 1;
  iov[0] = (struct iovec){"abcd", 4};
  assert(sendmsg(SOCKET_FD, &msg, MSG_NOSIGNAL) == 2);
  msg = (struct msghdr){0};
  assert(!sendmsg(SOCKET_FD, &msg, MSG_NOSIGNAL));
}

static void receiving(void) {
  _Alignas(struct cmsghdr) unsigned char
      control[CMSG_SPACE(MAX_FDS * sizeof(int)) + 8];
  char data[5] = {0};
  struct iovec iov[] = {{data, 2}, {data + 2, 2}};
  struct sockaddr_un name = {0};
  struct msghdr msg = {.msg_iov = iov,
                       .msg_iovlen = 2,
                       .msg_name = &name,
                       .msg_namelen = sizeof(name),
                       .msg_control = control,
                       .msg_controllen = CMSG_SPACE(sizeof(int)) + 1};
  memset(control, 0xff, sizeof(control));
  expected_count = 1;
  available = 2;
  interrupt_once = 1;
  calls = 0;
  assert(recvmsg(SOCKET_FD, &msg, MSG_CMSG_CLOEXEC) == 9);
  assert(calls == 2 && !deferred && !strcmp(data, "abcd"));
  assert(name.sun_family == AF_UNIX && !strcmp(name.sun_path, "a"));
  assert(msg.msg_namelen == offsetof(struct sockaddr_un, sun_path) + 2);
  assert(msg.msg_flags == (MSG_TRUNC | MSG_CTRUNC));
  assert(msg.msg_controllen == CMSG_SPACE(sizeof(int)));
  assert(control[msg.msg_controllen] == 0xff);
  struct cmsghdr *hdr = CMSG_FIRSTHDR(&msg);
  assert(hdr && hdr->cmsg_len == CMSG_LEN(sizeof(int)));
  assert(hdr->cmsg_level == SOL_SOCKET && hdr->cmsg_type == SCM_RIGHTS);
  int received[2];
  memcpy(received, CMSG_DATA(hdr), sizeof(int));
  assert(received[0] == 20 && !CMSG_NXTHDR(&msg, hdr));

  msg.msg_iovlen = 1;
  msg.msg_controllen = sizeof(control);
  expected_count = MAX_FDS;
  assert(recvmsg(SOCKET_FD, &msg, MSG_CMSG_CLOEXEC) == 2);
  assert(!msg.msg_flags && msg.msg_controllen == CMSG_SPACE(sizeof(received)));
  assert(hdr->cmsg_len == CMSG_LEN(sizeof(received)));
  memcpy(received, CMSG_DATA(hdr), sizeof(received));
  assert(received[0] == 20 && received[1] == 21);
  assert(msg.msg_namelen == offsetof(struct sockaddr_un, sun_path) + 2);

  available = 0;
  expected_count = 2;
  assert(recvmsg(SOCKET_FD, &msg, MSG_CMSG_CLOEXEC) == 2);
  assert(!msg.msg_controllen && !msg.msg_flags);
  available = 1;
  expected_count = 0;
  msg.msg_controllen = CMSG_SPACE(sizeof(int)) - 1;
  assert(recvmsg(SOCKET_FD, &msg, MSG_CMSG_CLOEXEC) == 2);
  assert(!msg.msg_controllen && msg.msg_flags == MSG_CTRUNC);
  msg = (struct msghdr){0};
  assert(!recvmsg(SOCKET_FD, &msg, MSG_CMSG_CLOEXEC));
  assert(!msg.msg_controllen && msg.msg_flags == MSG_CTRUNC);
}

// Direct payload writes cannot redirect the subsequent control copy.
static void overlapping_output(void) {
  _Alignas(struct cmsghdr) unsigned char control[CMSG_SPACE(sizeof(int))];
  struct msghdr msg = {.msg_control = control,
                       .msg_controllen = sizeof(control)};
  struct iovec iov = {&msg.msg_control, sizeof(msg.msg_control)};
  msg.msg_iov = &iov;
  msg.msg_iovlen = 1;
  expected_count = available = 1;
  assert(recvmsg(SOCKET_FD, &msg, MSG_CMSG_CLOEXEC) == 9);
  int fd;
  memcpy(&fd, CMSG_DATA(control), sizeof(fd));
  assert(fd == 20 && msg.msg_controllen == sizeof(control));
}

int main(void) {
  credentials();
  invalid_control();
  sending();
  receiving();
  overlapping_output();
  return 0;
}
