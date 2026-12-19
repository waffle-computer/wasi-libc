#include <errno.h>
#include <sys/socket.h>
#include <wasi/version.h>

#if defined(__wasip1__)
#include <ifaddrs.h>
#include <stdlib.h>

// Stock WASI preview 1 does not provide socket creation, addressing, or
// socket options beyond getsockopt(SO_TYPE). Weak defaults keep pure WASI
// and Wasmtime binaries free of runtime_net imports until waffle-sockets.o
// is explicitly linked.
static int fail_nosys(void) {
  errno = ENOSYS;
  return -1;
}

__attribute__((__weak__)) int getifaddrs(struct ifaddrs **out) {
  *out = NULL;
  return fail_nosys();
}

// The list head is the base of the socket profile's single allocation.
void freeifaddrs(struct ifaddrs *head) {
  free(head);
}

__attribute__((__weak__)) int socket(int domain, int type, int protocol) {
  (void)domain;
  (void)type;
  (void)protocol;
  return fail_nosys();
}

__attribute__((__weak__)) int socketpair(int domain, int type, int protocol,
                                         int sv[2]) {
  (void)domain;
  (void)type;
  (void)protocol;
  (void)sv;
  return fail_nosys();
}

__attribute__((__weak__)) int bind(int fd, const struct sockaddr *addr,
                                   socklen_t addrlen) {
  (void)fd;
  (void)addr;
  (void)addrlen;
  return fail_nosys();
}

__attribute__((__weak__)) int listen(int fd, int backlog) {
  (void)fd;
  (void)backlog;
  return fail_nosys();
}

__attribute__((__weak__)) int connect(int fd, const struct sockaddr *addr,
                                      socklen_t addrlen) {
  (void)fd;
  (void)addr;
  (void)addrlen;
  return fail_nosys();
}

__attribute__((__weak__)) int getsockname(int fd, struct sockaddr *restrict addr,
                                          socklen_t *restrict addrlen) {
  (void)fd;
  (void)addr;
  (void)addrlen;
  return fail_nosys();
}

__attribute__((__weak__)) int getpeername(int fd, struct sockaddr *restrict addr,
                                          socklen_t *restrict addrlen) {
  (void)fd;
  (void)addr;
  (void)addrlen;
  return fail_nosys();
}

__attribute__((__weak__)) int setsockopt(int fd, int level, int option_name,
                                         const void *option_value,
                                         socklen_t option_len) {
  (void)fd;
  (void)level;
  (void)option_name;
  (void)option_value;
  (void)option_len;
  return fail_nosys();
}

__attribute__((__weak__)) ssize_t sendto(int fd, const void *buf, size_t len,
                                         int flags,
                                         const struct sockaddr *dest_addr,
                                         socklen_t addrlen) {
  (void)fd;
  (void)buf;
  (void)len;
  (void)flags;
  (void)dest_addr;
  (void)addrlen;
  return fail_nosys();
}

__attribute__((__weak__)) ssize_t recvfrom(int fd, void *restrict buf,
                                           size_t len, int flags,
                                           struct sockaddr *restrict src_addr,
                                           socklen_t *restrict addrlen) {
  (void)fd;
  (void)buf;
  (void)len;
  (void)flags;
  (void)src_addr;
  (void)addrlen;
  return fail_nosys();
}

__attribute__((__weak__)) ssize_t sendmsg(int fd, const struct msghdr *msg,
                                          int flags) {
  (void)fd;
  (void)flags;
  if (msg != NULL && msg->msg_controllen > 0) {
    errno = EOPNOTSUPP;
    return -1;
  }
  return fail_nosys();
}

__attribute__((__weak__)) ssize_t recvmsg(int fd, struct msghdr *msg,
                                          int flags) {
  (void)fd;
  (void)flags;
  if (msg != NULL && msg->msg_controllen > 0) {
    errno = EOPNOTSUPP;
    return -1;
  }
  return fail_nosys();
}
#endif
