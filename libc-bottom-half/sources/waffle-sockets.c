// Waffle's opt-in POSIX sockets layer over the runtime_net host imports.
// Compiled with -ffunction-sections so linking waffle-sockets.o with
// -Wl,--gc-sections emits only the runtime_net imports actually used.
#define _GNU_SOURCE
#include <wasi/version.h>
#if !defined(__wasip1__)
#error "waffle-sockets.c is only built for WASI preview 1"
#endif

#include <errno.h>
#include <limits.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/uio.h>
#include <sys/un.h>
#include <wasi/waffle_cancel.h>
#include <wasi/waffle_fork.h>

extern void __waffle_signal_defer_enter(void) __attribute__((__weak__));
extern int __waffle_signal_defer_exit(void) __attribute__((__weak__));

#define RUNTIME_NET(name)                                                      \
  __attribute__((import_module("runtime_net"), import_name(name)))

RUNTIME_NET("socket") extern uint32_t
__waffle_rn_socket(uint32_t domain, uint32_t type, uint32_t protocol,
                   uint32_t *out_fd);
RUNTIME_NET("socketpair") extern uint32_t
__waffle_rn_socketpair(uint32_t domain, uint32_t type, uint32_t protocol,
                       uint32_t *out_fds);
RUNTIME_NET("bind") extern uint32_t
__waffle_rn_bind(uint32_t fd, const void *addr, uint32_t addr_len);
RUNTIME_NET("listen") extern uint32_t
__waffle_rn_listen(uint32_t fd, int32_t backlog);
RUNTIME_NET("connect") extern uint32_t
__waffle_rn_connect(uint32_t fd, const void *addr, uint32_t addr_len);
RUNTIME_NET("accept4") extern uint32_t
__waffle_rn_accept4(uint32_t fd, void *addr, uint32_t *addr_len, uint32_t flags,
                    uint32_t *out_fd);
RUNTIME_NET("getsockname") extern uint32_t
__waffle_rn_getsockname(uint32_t fd, void *addr, uint32_t *addr_len);
RUNTIME_NET("getpeername") extern uint32_t
__waffle_rn_getpeername(uint32_t fd, void *addr, uint32_t *addr_len);
RUNTIME_NET("getsockopt") extern uint32_t
__waffle_rn_getsockopt(uint32_t fd, int32_t level, int32_t optname, void *val,
                       uint32_t *len);
RUNTIME_NET("setsockopt") extern uint32_t
__waffle_rn_setsockopt(uint32_t fd, int32_t level, int32_t optname,
                       const void *val, uint32_t len);
RUNTIME_NET("send") extern uint32_t
__waffle_rn_send(uint32_t fd, const void *buf, uint32_t len, uint32_t flags,
                 uint32_t *out_len);
RUNTIME_NET("recv") extern uint32_t
__waffle_rn_recv(uint32_t fd, void *buf, uint32_t len, uint32_t flags,
                 uint32_t *out_len);
RUNTIME_NET("sendto") extern uint32_t
__waffle_rn_sendto(uint32_t fd, const void *buf, uint32_t len, uint32_t flags,
                   const void *addr, uint32_t addr_len, uint32_t *out_len);
RUNTIME_NET("recvfrom") extern uint32_t
__waffle_rn_recvfrom(uint32_t fd, void *buf, uint32_t len, uint32_t flags,
                     void *addr, uint32_t *addr_len, uint32_t *out_len,
                     uint32_t *out_flags);
RUNTIME_NET("sendmsg") extern uint32_t
__waffle_rn_sendmsg(uint32_t fd, const void *buf, uint32_t len, uint32_t flags,
                    const void *addr, uint32_t addr_len, const int32_t *fds,
                    uint32_t fds_count, uint32_t *out_len);
RUNTIME_NET("recvmsg") extern uint32_t
__waffle_rn_recvmsg(uint32_t fd, void *buf, uint32_t len, uint32_t flags,
                    void *addr, uint32_t *addr_len, int32_t *fds,
                    uint32_t fds_cap, uint32_t *out_len, uint32_t *out_flags,
                    uint32_t *out_fds_count);
RUNTIME_NET("shutdown") extern uint32_t
__waffle_rn_shutdown(uint32_t fd, uint32_t how);

#define WIRE_DOMAIN_UNSPEC 0u
#define WIRE_DOMAIN_INET4 1u
#define WIRE_DOMAIN_INET6 2u
#define WIRE_DOMAIN_UNIX 3u
#define WIRE_TYPE_STREAM 1u
#define WIRE_TYPE_DGRAM 2u
#define WIRE_MSG_CTRUNC 0x08u
#define WIRE_MSG_CMSG_CLOEXEC 0x40000000u
#define WIRE_MSG_TRUNC 0x20u
#define WIRE_SOL_SOCKET 1
#define WIRE_SOL_TCP 6
#define WIRE_SOL_IPV6 41
#define WIRE_SO_TYPE 3
#define WIRE_SO_PEERCRED 17
#define WIRE_SO_RCVTIMEO 20
#define WIRE_SO_SNDTIMEO 21
#define WIRE_INET4_LEN 7u
#define WIRE_INET6_LEN 23u
#define WIRE_UNIX_PATH_MAX 108u
#define WIRE_ADDR_BUF_LEN 128u
// Largest datagram payload: 65,535 less the 8-byte UDP header.
#define WIRE_DATAGRAM_MAX 65527u
#define SCM_MAX_FD 253u
#define MSG_STACK_BUF_LEN 4096u

// Layout, alignment, and wire-constant invariants verified at compile time.
_Static_assert(AF_INET == 1 && AF_INET6 == 2 && AF_UNIX == 3 && AF_LOCAL == 3,
               "AF_* must match runtime_net wire domains");
_Static_assert(PF_INET == AF_INET && PF_INET6 == AF_INET6 &&
                   PF_UNIX == AF_UNIX && PF_LOCAL == AF_UNIX,
               "PF_* must match AF_*");
_Static_assert(SOCK_STREAM == 6 && SOCK_DGRAM == 5, "WASI SOCK_* constants");
_Static_assert(SOCK_NONBLOCK == 0x4000 && SOCK_CLOEXEC == 0x2000,
               "SOCK_NONBLOCK / SOCK_CLOEXEC must match runtime_net flags");
_Static_assert(SHUT_RD == 1 && SHUT_WR == 2 && SHUT_RDWR == 3,
               "SHUT_* must match runtime_net values");
_Static_assert(MSG_PEEK == 1 && MSG_WAITALL == 2 && MSG_DONTWAIT == 0x40 &&
                   MSG_NOSIGNAL == 0x4000 && MSG_TRUNC == WIRE_MSG_TRUNC,
               "MSG_* must match runtime_net wire flags");
_Static_assert(MSG_CTRUNC == WIRE_MSG_CTRUNC &&
                   MSG_CMSG_CLOEXEC == WIRE_MSG_CMSG_CLOEXEC &&
                   SO_PEERCRED == WIRE_SO_PEERCRED && SCM_RIGHTS == 0x01,
               "ancillary flags and socket options");
_Static_assert(sizeof(struct cmsghdr) == 12 && _Alignof(struct cmsghdr) == 4 &&
                   offsetof(struct cmsghdr, cmsg_len) == 0 &&
                   offsetof(struct cmsghdr, cmsg_level) == 4 &&
                   offsetof(struct cmsghdr, cmsg_type) == 8 &&
                   CMSG_LEN(0) == sizeof(struct cmsghdr) &&
                   CMSG_SPACE(sizeof(int)) == 16 && sizeof(int) == 4,
               "wasm32 control message layout");
_Static_assert(sizeof(struct ucred) == 12 && _Alignof(struct ucred) == 4 &&
                   offsetof(struct ucred, pid) == 0 &&
                   offsetof(struct ucred, uid) == 4 &&
                   offsetof(struct ucred, gid) == 8,
               "runtime_net peer credential layout");
_Static_assert(AF_UNSPEC == 0 && SO_BROADCAST == 6 && SO_TYPE == WIRE_SO_TYPE,
               "AF_UNSPEC / SO_BROADCAST / SO_TYPE constants");
_Static_assert(SOL_SOCKET == 0x7fffffff && SOL_TCP == 6 && SOL_IPV6 == 41,
               "SOL_* constants");
_Static_assert(TCP_NODELAY == 1 && IPV6_V6ONLY == 26,
               "TCP_NODELAY / IPV6_V6ONLY constants");
_Static_assert(SO_REUSEADDR == 2 && SO_TYPE == 3 && SO_ERROR == 4 &&
                   SO_SNDBUF == 7 && SO_RCVBUF == 8 && SO_KEEPALIVE == 9 &&
                   SO_LINGER == 13 && SO_RCVTIMEO == 20 && SO_SNDTIMEO == 21 &&
                   SO_ACCEPTCONN == 30 && SO_PROTOCOL == 38 && SO_DOMAIN == 39,
               "SO_* constants");
_Static_assert(sizeof(sa_family_t) == 2 && sizeof(in_port_t) == 2,
               "sa_family_t and in_port_t must be 16-bit");
_Static_assert(sizeof(struct in_addr) == 4 && sizeof(struct in6_addr) == 16,
               "in_addr and in6_addr sizes");
_Static_assert(offsetof(struct sockaddr, sa_family) == 0,
               "sockaddr.sa_family offset");
_Static_assert(offsetof(struct sockaddr_in, sin_family) == 0 &&
                   offsetof(struct sockaddr_in, sin_port) == 2 &&
                   offsetof(struct sockaddr_in, sin_addr) == 4 &&
                   sizeof(struct sockaddr_in) >= 8,
               "sockaddr_in layout");
_Static_assert(offsetof(struct sockaddr_in6, sin6_family) == 0 &&
                   offsetof(struct sockaddr_in6, sin6_port) == 2 &&
                   offsetof(struct sockaddr_in6, sin6_flowinfo) == 4 &&
                   offsetof(struct sockaddr_in6, sin6_addr) == 8 &&
                   offsetof(struct sockaddr_in6, sin6_scope_id) == 24 &&
                   sizeof(struct sockaddr_in6) >= 28,
               "sockaddr_in6 layout");
_Static_assert(offsetof(struct sockaddr_un, sun_family) == 0 &&
                   offsetof(struct sockaddr_un, sun_path) == 2 &&
                   sizeof(((struct sockaddr_un *)0)->sun_path) == 108,
               "sockaddr_un layout");
_Static_assert(sizeof(struct sockaddr_storage) == 128,
               "sockaddr_storage must be 128 bytes");
_Static_assert(sizeof(struct sockaddr_storage) >= sizeof(struct sockaddr_un) &&
                   sizeof(struct sockaddr_storage) >= sizeof(struct sockaddr_in6) &&
                   sizeof(struct sockaddr_storage) >= sizeof(struct sockaddr_in),
               "sockaddr_storage holds all sockaddr variants");
_Static_assert(_Alignof(struct sockaddr_storage) >= _Alignof(struct sockaddr_un) &&
                   _Alignof(struct sockaddr_storage) >= _Alignof(struct sockaddr_in6) &&
                   _Alignof(struct sockaddr_storage) >= _Alignof(struct sockaddr_in),
               "sockaddr_storage alignment covers all sockaddr variants");
_Static_assert(sizeof(struct linger) == 8 &&
                   offsetof(struct linger, l_onoff) == 0 &&
                   offsetof(struct linger, l_linger) == 4,
               "linger layout");
_Static_assert(sizeof(struct timeval) == 16 &&
                   offsetof(struct timeval, tv_sec) == 0 &&
                   offsetof(struct timeval, tv_usec) == 8,
               "timeval layout");

static int fail(uint32_t err) {
  errno = (int)err;
  return -1;
}

static ssize_t fail_ssize(uint32_t err) {
  errno = (int)err;
  return -1;
}

static int valid_user_span(const void *ptr, size_t len) {
  if (len == 0)
    return 1;
  if (ptr == NULL)
    return 0;
  uint64_t mem_bytes = (uint64_t)__builtin_wasm_memory_size(0) * 65536ull;
  uint64_t addr = (uint64_t)(uintptr_t)ptr;
  return addr <= mem_bytes && (uint64_t)len <= mem_bytes - addr;
}

static int translate_socket_type(int type, uint32_t *out_wire) {
  uint32_t u = (uint32_t)type;
  uint32_t flags = u & (uint32_t)(SOCK_NONBLOCK | SOCK_CLOEXEC);
  uint32_t base = u & ~(uint32_t)(SOCK_NONBLOCK | SOCK_CLOEXEC);
  if ((base & ~0xffu) != 0)
    return EINVAL;
  if (base == (uint32_t)SOCK_STREAM) {
    *out_wire = WIRE_TYPE_STREAM | flags;
    return 0;
  }
  if (base == (uint32_t)SOCK_DGRAM) {
    *out_wire = WIRE_TYPE_DGRAM | flags;
    return 0;
  }
  return EINVAL;
}

static int encode_unix_sockaddr(const uint8_t *raw, socklen_t addrlen,
                                uint8_t wire[WIRE_ADDR_BUF_LEN],
                                uint32_t *out_len) {
  const socklen_t path_off = (socklen_t)offsetof(struct sockaddr_un, sun_path);
  if (addrlen < path_off)
    return EINVAL;
  if (addrlen > (socklen_t)sizeof(struct sockaddr_un))
    return EINVAL;
  size_t avail = (size_t)(addrlen - path_off);
  // On wasm32, struct sockaddr_un has 2 bytes of trailing alignment padding
  // past sun_path[108] (sizeof == 112). Clamp sizeof(sockaddr_un) to 108.
  if (avail > WIRE_UNIX_PATH_MAX)
    avail = WIRE_UNIX_PATH_MAX;
  wire[0] = (uint8_t)WIRE_DOMAIN_UNIX;
  if (avail == 0) {
    *out_len = 1u;
    return 0;
  }
  const uint8_t *path = raw + path_off;
  if (path[0] == 0) {
    // Abstract namespace: preserve exact bytes including leading and inner NULs.
    memcpy(wire + 1, path, avail);
    *out_len = (uint32_t)(1u + avail);
    return 0;
  }
  const uint8_t *nul = memchr(path, 0, avail);
  size_t path_len = nul != NULL ? (size_t)(nul - path) : avail;
  memcpy(wire + 1, path, path_len);
  *out_len = (uint32_t)(1u + path_len);
  return 0;
}

static int encode_sockaddr(const struct sockaddr *addr, socklen_t addrlen,
                           uint8_t wire[WIRE_ADDR_BUF_LEN], uint32_t *out_len) {
  if (addr == NULL)
    return EFAULT;
  if (addrlen < (socklen_t)sizeof(sa_family_t))
    return EINVAL;
  if (!valid_user_span(addr, addrlen))
    return EFAULT;
  const uint8_t *raw = (const uint8_t *)addr;
  sa_family_t family = 0;
  memcpy(&family, raw, sizeof(family));
  if (family == AF_INET) {
    const socklen_t min_len =
        (socklen_t)(offsetof(struct sockaddr_in, sin_addr) +
                    sizeof(struct in_addr));
    if (addrlen < min_len)
      return EINVAL;
    wire[0] = (uint8_t)WIRE_DOMAIN_INET4;
    memcpy(wire + 1, raw + offsetof(struct sockaddr_in, sin_port), 2);
    memcpy(wire + 3, raw + offsetof(struct sockaddr_in, sin_addr), 4);
    *out_len = WIRE_INET4_LEN;
    return 0;
  }
  if (family == AF_INET6) {
    const socklen_t min_len =
        (socklen_t)(offsetof(struct sockaddr_in6, sin6_scope_id) +
                    sizeof(unsigned));
    if (addrlen < min_len)
      return EINVAL;
    wire[0] = (uint8_t)WIRE_DOMAIN_INET6;
    memcpy(wire + 1, raw + offsetof(struct sockaddr_in6, sin6_port), 2);
    memcpy(wire + 3, raw + offsetof(struct sockaddr_in6, sin6_addr), 16);
    memcpy(wire + 19, raw + offsetof(struct sockaddr_in6, sin6_scope_id), 4);
    *out_len = WIRE_INET6_LEN;
    return 0;
  }
  if (family == AF_UNIX)
    return encode_unix_sockaddr(raw, addrlen, wire, out_len);
  return EAFNOSUPPORT;
}

static void copy_out_sockaddr(const void *src, socklen_t full_len,
                              struct sockaddr *dst, socklen_t *dst_len) {
  socklen_t copy_len = *dst_len < full_len ? *dst_len : full_len;
  if (copy_len > 0)
    memcpy(dst, src, copy_len);
  *dst_len = full_len;
}

static int decode_sockaddr(const uint8_t *wire, uint32_t wire_len,
                           struct sockaddr *addr, socklen_t *addrlen) {
  if (wire_len == 0) {
    *addrlen = 0;
    return 0;
  }
  uint8_t domain = wire[0];
  if (domain == WIRE_DOMAIN_INET4) {
    if (wire_len < WIRE_INET4_LEN)
      return EINVAL;
    struct sockaddr_in sin;
    memset(&sin, 0, sizeof(sin));
    sin.sin_family = AF_INET;
    memcpy(&sin.sin_port, wire + 1, 2);
    memcpy(&sin.sin_addr, wire + 3, 4);
    copy_out_sockaddr(&sin, (socklen_t)sizeof(sin), addr, addrlen);
    return 0;
  }
  if (domain == WIRE_DOMAIN_INET6) {
    if (wire_len < WIRE_INET6_LEN)
      return EINVAL;
    struct sockaddr_in6 sin6;
    memset(&sin6, 0, sizeof(sin6));
    sin6.sin6_family = AF_INET6;
    memcpy(&sin6.sin6_port, wire + 1, 2);
    memcpy(&sin6.sin6_addr, wire + 3, 16);
    memcpy(&sin6.sin6_scope_id, wire + 19, 4);
    copy_out_sockaddr(&sin6, (socklen_t)sizeof(sin6), addr, addrlen);
    return 0;
  }
  if (domain == WIRE_DOMAIN_UNIX) {
    struct sockaddr_un sun;
    memset(&sun, 0, sizeof(sun));
    sun.sun_family = AF_UNIX;
    size_t path_len = wire_len - 1u;
    if (path_len > WIRE_UNIX_PATH_MAX)
      path_len = WIRE_UNIX_PATH_MAX;
    socklen_t base = (socklen_t)offsetof(struct sockaddr_un, sun_path);
    if (path_len == 0) {
      copy_out_sockaddr(&sun, base, addr, addrlen);
      return 0;
    }
    memcpy(sun.sun_path, wire + 1, path_len);
    socklen_t full_len = base + (socklen_t)path_len;
    if (wire[1] != 0 && path_len < WIRE_UNIX_PATH_MAX) {
      sun.sun_path[path_len] = '\0';
      full_len += 1u;
    }
    copy_out_sockaddr(&sun, full_len, addr, addrlen);
    return 0;
  }
  return EINVAL;
}

static void translate_sockopt(int level, int optname, int32_t *out_level,
                              int32_t *out_opt) {
  if (level == SOL_SOCKET) {
    *out_level = WIRE_SOL_SOCKET;
    if (optname == SO_PEERCRED)
      *out_opt = WIRE_SO_PEERCRED;
    else if (optname == SO_RCVTIMEO)
      *out_opt = WIRE_SO_RCVTIMEO;
    else if (optname == SO_SNDTIMEO)
      *out_opt = WIRE_SO_SNDTIMEO;
    else
      *out_opt = (int32_t)optname;
    return;
  }
  if (level == SOL_TCP) {
    *out_level = WIRE_SOL_TCP;
    *out_opt = (int32_t)optname;
    return;
  }
  if (level == SOL_IPV6) {
    *out_level = WIRE_SOL_IPV6;
    *out_opt = (int32_t)optname;
    return;
  }
  *out_level = -1;
  *out_opt = -1;
}

int socket(int domain, int type, int protocol) {
  uint32_t wire_type = 0;
  int err = translate_socket_type(type, &wire_type);
  if (err != 0)
    return fail((uint32_t)err);
  uint32_t out_fd = 0;
  uint32_t rc =
      __waffle_rn_socket((uint32_t)domain, wire_type, (uint32_t)protocol, &out_fd);
  if (rc != 0)
    return fail(rc);
  return (int)out_fd;
}

int socketpair(int domain, int type, int protocol, int sv[2]) {
  if (!valid_user_span(sv, 2u * sizeof(int)))
    return fail(EFAULT);
  uint32_t wire_type = 0;
  int err = translate_socket_type(type, &wire_type);
  if (err != 0)
    return fail((uint32_t)err);
  uint32_t out_fds[2] = {0, 0};
  uint32_t rc = __waffle_rn_socketpair((uint32_t)domain, wire_type,
                                       (uint32_t)protocol, out_fds);
  if (rc != 0)
    return fail(rc);
  sv[0] = (int)out_fds[0];
  sv[1] = (int)out_fds[1];
  return 0;
}

int bind(int fd, const struct sockaddr *addr, socklen_t addrlen) {
  if (fd < 0)
    return fail(EBADF);
  uint8_t wire[WIRE_ADDR_BUF_LEN];
  uint32_t wire_len = 0;
  int enc_err = encode_sockaddr(addr, addrlen, wire, &wire_len);
  if (enc_err != 0)
    return fail((uint32_t)enc_err);
  uint32_t rc = __waffle_rn_bind((uint32_t)fd, wire, wire_len);
  return rc == 0 ? 0 : fail(rc);
}

int listen(int fd, int backlog) {
  if (fd < 0)
    return fail(EBADF);
  uint32_t rc = __waffle_rn_listen((uint32_t)fd, (int32_t)backlog);
  return rc == 0 ? 0 : fail(rc);
}

// connect(AF_UNSPEC) dissolves a datagram association; it travels as the
// one-byte wire family 0.
static int is_unspec(const struct sockaddr *addr, socklen_t addrlen) {
  if (addr == NULL || addrlen < (socklen_t)sizeof(sa_family_t) ||
      !valid_user_span(addr, sizeof(sa_family_t)))
    return 0;
  sa_family_t family = 0;
  memcpy(&family, addr, sizeof(family));
  return family == AF_UNSPEC;
}

static int connect_point(int fd, const struct sockaddr *addr,
                         socklen_t addrlen) {
  if (fd < 0)
    return fail(EBADF);
  uint8_t wire[WIRE_ADDR_BUF_LEN];
  uint32_t wire_len = 1u;
  if (is_unspec(addr, addrlen)) {
    wire[0] = (uint8_t)WIRE_DOMAIN_UNSPEC;
  } else {
    int enc_err = encode_sockaddr(addr, addrlen, wire, &wire_len);
    if (enc_err != 0)
      return fail((uint32_t)enc_err);
  }
  uint32_t rc = WAFFLE_CANCEL_WINDOW(
      EINTR, __waffle_rn_connect((uint32_t)fd, wire, wire_len));
  return rc == 0 ? 0 : fail(rc);
}

int connect(int fd, const struct sockaddr *addr, socklen_t addrlen) {
  int outer = __waffle_cancel_point_enter();
  return __waffle_cancel_point_finish(outer, connect_point(fd, addr, addrlen));
}

static int accept4_with_addr(int fd, struct sockaddr *restrict addr,
                             socklen_t *restrict addrlen, int flags) {
  int can_defer = __waffle_signal_defer_enter && __waffle_signal_defer_exit;
  for (;;) {
    uint8_t wire[WIRE_ADDR_BUF_LEN];
    uint32_t wire_len = sizeof(wire);
    uint32_t out_fd = 0;
    if (can_defer)
      __waffle_signal_defer_enter();
    uint32_t rc = WAFFLE_CANCEL_WINDOW(
        EINTR, __waffle_rn_accept4((uint32_t)fd, wire, &wire_len,
                                   (uint32_t)flags, &out_fd));
    int dec_err = 0;
    if (rc == 0) {
      uint32_t clamped = wire_len < sizeof(wire) ? wire_len : sizeof(wire);
      dec_err = decode_sockaddr(wire, clamped, addr, addrlen);
    }
    int restart = can_defer ? __waffle_signal_defer_exit() : 0;
    if (rc == EINTR && restart == 1 && !__waffle_cancel_interrupts())
      continue;
    if (rc != 0)
      return fail(rc);
    if (dec_err != 0)
      return fail((uint32_t)dec_err);
    return (int)out_fd;
  }
}

static int accept4_point(int fd, struct sockaddr *restrict addr,
                         socklen_t *restrict addrlen, int flags) {
  if (fd < 0)
    return fail(EBADF);
  if (addr != NULL) {
    if (!valid_user_span(addrlen, sizeof(*addrlen)))
      return fail(EFAULT);
    if (!valid_user_span(addr, *addrlen))
      return fail(EFAULT);
  }
  if (((uint32_t)flags & ~(uint32_t)(SOCK_NONBLOCK | SOCK_CLOEXEC)) != 0)
    return fail(EINVAL);
  if (addr != NULL)
    return accept4_with_addr(fd, addr, addrlen, flags);
  uint32_t out_fd = 0;
  uint32_t rc = WAFFLE_CANCEL_WINDOW(
      EINTR,
      __waffle_rn_accept4((uint32_t)fd, NULL, NULL, (uint32_t)flags, &out_fd));
  return rc != 0 ? fail(rc) : (int)out_fd;
}

// An accepted connection is a committed result: the cancel acts at the next
// point.
int accept4(int fd, struct sockaddr *restrict addr, socklen_t *restrict addrlen,
            int flags) {
  int outer = __waffle_cancel_point_enter();
  return __waffle_cancel_point_finish(outer,
                                      accept4_point(fd, addr, addrlen, flags));
}

int accept(int fd, struct sockaddr *restrict addr,
           socklen_t *restrict addrlen) {
  return accept4(fd, addr, addrlen, 0);
}

int getsockname(int fd, struct sockaddr *restrict addr,
                socklen_t *restrict addrlen) {
  if (fd < 0)
    return fail(EBADF);
  if (addr == NULL || !valid_user_span(addrlen, sizeof(*addrlen)))
    return fail(EFAULT);
  if (!valid_user_span(addr, *addrlen))
    return fail(EFAULT);
  uint8_t wire[WIRE_ADDR_BUF_LEN];
  uint32_t wire_len = sizeof(wire);
  uint32_t rc = __waffle_rn_getsockname((uint32_t)fd, wire, &wire_len);
  if (rc != 0)
    return fail(rc);
  uint32_t clamped = wire_len < sizeof(wire) ? wire_len : sizeof(wire);
  int dec_err = decode_sockaddr(wire, clamped, addr, addrlen);
  return dec_err == 0 ? 0 : fail((uint32_t)dec_err);
}

int getpeername(int fd, struct sockaddr *restrict addr,
                socklen_t *restrict addrlen) {
  if (fd < 0)
    return fail(EBADF);
  if (addr == NULL || !valid_user_span(addrlen, sizeof(*addrlen)))
    return fail(EFAULT);
  if (!valid_user_span(addr, *addrlen))
    return fail(EFAULT);
  uint8_t wire[WIRE_ADDR_BUF_LEN];
  uint32_t wire_len = sizeof(wire);
  uint32_t rc = __waffle_rn_getpeername((uint32_t)fd, wire, &wire_len);
  if (rc != 0)
    return fail(rc);
  uint32_t clamped = wire_len < sizeof(wire) ? wire_len : sizeof(wire);
  int dec_err = decode_sockaddr(wire, clamped, addr, addrlen);
  return dec_err == 0 ? 0 : fail((uint32_t)dec_err);
}

int getsockopt(int fd, int level, int option_name, void *restrict option_value,
               socklen_t *restrict option_len) {
  if (fd < 0)
    return fail(EBADF);
  if (!valid_user_span(option_len, sizeof(*option_len)))
    return fail(EFAULT);
  if (!valid_user_span(option_value, *option_len))
    return fail(EFAULT);
  int32_t wire_level = 0;
  int32_t wire_opt = 0;
  translate_sockopt(level, option_name, &wire_level, &wire_opt);
  if (level == SOL_SOCKET && option_name == SO_TYPE) {
    int32_t wire_type = 0;
    uint32_t len = sizeof(wire_type);
    uint32_t rc = __waffle_rn_getsockopt((uint32_t)fd, wire_level, wire_opt,
                                         &wire_type, &len);
    if (rc != 0)
      return fail(rc);
    int32_t c_type = wire_type;
    if (wire_type == (int32_t)WIRE_TYPE_STREAM)
      c_type = SOCK_STREAM;
    else if (wire_type == (int32_t)WIRE_TYPE_DGRAM)
      c_type = SOCK_DGRAM;
    socklen_t copy_len = *option_len < (socklen_t)sizeof(c_type)
                             ? *option_len
                             : (socklen_t)sizeof(c_type);
    if (copy_len > 0)
      memcpy(option_value, &c_type, copy_len);
    *option_len = copy_len;
    return 0;
  }
  uint8_t dummy = 0;
  uint32_t orig_len = *option_len;
  uint32_t len = orig_len;
  uint32_t rc = __waffle_rn_getsockopt(
      (uint32_t)fd, wire_level, wire_opt,
      option_value != NULL ? option_value : &dummy, &len);
  if (rc != 0)
    return fail(rc);
  *option_len = len < orig_len ? len : orig_len;
  return 0;
}

int setsockopt(int fd, int level, int option_name, const void *option_value,
               socklen_t option_len) {
  if (fd < 0)
    return fail(EBADF);
  if (!valid_user_span(option_value, option_len))
    return fail(EFAULT);
  int32_t wire_level = 0;
  int32_t wire_opt = 0;
  translate_sockopt(level, option_name, &wire_level, &wire_opt);
  uint8_t dummy = 0;
  uint32_t rc = __waffle_rn_setsockopt(
      (uint32_t)fd, wire_level, wire_opt,
      option_value != NULL ? option_value : &dummy, option_len);
  return rc == 0 ? 0 : fail(rc);
}

static ssize_t finish_send(uint32_t rc, uint32_t written) {
  if (rc != 0) {
    if (rc == EPIPE && __waffle_fork_check_pipe_landing)
      __waffle_fork_check_pipe_landing(EPIPE);
    return fail_ssize(rc);
  }
  return (ssize_t)written;
}

static int check_send_buffer(int fd, const void *buffer, size_t *length) {
  if (fd < 0)
    return EBADF;
  if (*length > 0 && buffer == NULL)
    return EFAULT;
  if (*length > (size_t)SSIZE_MAX)
    *length = (size_t)SSIZE_MAX;
  return 0;
}

static ssize_t send_impl(int fd, const void *buffer, size_t length, int flags) {
  int err = check_send_buffer(fd, buffer, &length);
  if (err != 0)
    return fail_ssize((uint32_t)err);
  uint8_t dummy = 0;
  uint32_t written = 0;
  const void *data = buffer != NULL ? buffer : &dummy;
  uint32_t rc = WAFFLE_CANCEL_WINDOW(
      EINTR, __waffle_rn_send((uint32_t)fd, data, (uint32_t)length,
                              (uint32_t)flags, &written));
  return finish_send(rc, written);
}

// Whether fd is a datagram socket. Only paths that would otherwise copy or
// refuse something ask the runtime.
static int is_datagram(int fd) {
  int32_t wire_type = 0;
  uint32_t len = sizeof(wire_type);
  uint32_t rc = __waffle_rn_getsockopt((uint32_t)fd, WIRE_SOL_SOCKET,
                                       WIRE_SO_TYPE, &wire_type, &len);
  return rc == 0 && wire_type == (int32_t)WIRE_TYPE_DGRAM;
}

// One send to a destination: a datagram socket sends one whole datagram
// there. Every socket checks that the address is readable and no longer than
// sockaddr_storage; past that, a stream socket ignores an address it cannot
// parse, as TCP does, and the runtime refuses any address on a Unix stream.
static int encode_destination(int fd, const struct sockaddr *addr,
                              socklen_t addrlen, uint8_t *wire,
                              uint32_t *wire_len) {
  if (!valid_user_span(addr, addrlen))
    return EFAULT;
  int err = encode_sockaddr(addr, addrlen, wire, wire_len);
  if (err != 0 && is_datagram(fd))
    return err;
  if (err != 0) {
    wire[0] = (uint8_t)WIRE_DOMAIN_UNSPEC;
    *wire_len = 1;
  }
  return 0;
}

static ssize_t sendto_wire(int fd, const void *buffer, size_t length, int flags,
                           const struct sockaddr *dest_addr, socklen_t addrlen) {
  int err = check_send_buffer(fd, buffer, &length);
  if (err != 0)
    return fail_ssize((uint32_t)err);
  if (addrlen > (socklen_t)sizeof(struct sockaddr_storage))
    return fail_ssize(EINVAL);
  uint8_t wire[WIRE_ADDR_BUF_LEN];
  uint32_t wire_len = 0;
  err = encode_destination(fd, dest_addr, addrlen, wire, &wire_len);
  if (err != 0)
    return fail_ssize((uint32_t)err);
  uint8_t dummy = 0;
  uint32_t written = 0;
  const void *data = buffer != NULL ? buffer : &dummy;
  uint32_t rc = WAFFLE_CANCEL_WINDOW(
      EINTR, __waffle_rn_sendto((uint32_t)fd, data, (uint32_t)length,
                                (uint32_t)flags, wire, wire_len, &written));
  return finish_send(rc, written);
}

ssize_t send(int fd, const void *buffer, size_t length, int flags) {
  int outer = __waffle_cancel_point_enter();
  return __waffle_cancel_point_finish(outer,
                                      send_impl(fd, buffer, length, flags));
}

ssize_t sendto(int fd, const void *buf, size_t len, int flags,
               const struct sockaddr *dest_addr, socklen_t addrlen) {
  int outer = __waffle_cancel_point_enter();
  ssize_t n = dest_addr == NULL
                  ? send_impl(fd, buf, len, flags)
                  : sendto_wire(fd, buf, len, flags, dest_addr, addrlen);
  return __waffle_cancel_point_finish(outer, n);
}

static ssize_t recv_impl(int fd, void *restrict buffer, size_t length,
                         int flags) {
  if (fd < 0)
    return fail_ssize(EBADF);
  if (length > 0 && buffer == NULL)
    return fail_ssize(EFAULT);
  if (length > (size_t)SSIZE_MAX)
    length = (size_t)SSIZE_MAX;
  uint8_t dummy = 0;
  uint32_t read_len = 0;
  void *data = buffer != NULL ? buffer : &dummy;
  uint32_t rc = WAFFLE_CANCEL_WINDOW(
      EINTR, __waffle_rn_recv((uint32_t)fd, data, (uint32_t)length,
                              (uint32_t)flags, &read_len));
  if (rc != 0)
    return fail_ssize(rc);
  return (ssize_t)read_len;
}

ssize_t recv(int fd, void *restrict buffer, size_t length, int flags) {
  int outer = __waffle_cancel_point_enter();
  return __waffle_cancel_point_finish(outer,
                                      recv_impl(fd, buffer, length, flags));
}

// What recvfrom and recvmsg report besides the data: the source wire
// address (length 0 on a stream socket, which carries no source) and the
// output MSG_* flags.
struct received {
  uint8_t wire[WIRE_ADDR_BUF_LEN];
  uint32_t wire_len;
  uint32_t flags;
};

// One runtime_net.recvfrom. Returns the bytes copied, or the full datagram
// length with MSG_TRUNC.
static ssize_t receive_from(int fd, void *buf, size_t len, int flags,
                            struct received *got) {
  if (fd < 0)
    return fail_ssize(EBADF);
  if (len > 0 && buf == NULL)
    return fail_ssize(EFAULT);
  uint8_t dummy = 0;
  uint32_t read_len = 0;
  got->wire_len = sizeof(got->wire);
  got->flags = 0;
  void *data = buf != NULL ? buf : &dummy;
  uint32_t rc = WAFFLE_CANCEL_WINDOW(
      EINTR,
      __waffle_rn_recvfrom((uint32_t)fd, data, (uint32_t)len, (uint32_t)flags,
                           got->wire, &got->wire_len, &read_len, &got->flags));
  if (rc != 0)
    return fail_ssize(rc);
  if (got->wire_len > sizeof(got->wire))
    got->wire_len = sizeof(got->wire);
  got->flags &= WIRE_MSG_TRUNC;
  return (ssize_t)read_len;
}

// recvfrom()'s source: the datagram's sender, or the connected peer of a
// stream socket (addrlen 0 when it has none).
static int store_source(int fd, const struct received *got,
                        struct sockaddr *src_addr, socklen_t *addrlen) {
  if (got->wire_len > 0)
    return decode_sockaddr(got->wire, got->wire_len, src_addr, addrlen);
  if (getpeername(fd, src_addr, addrlen) != 0)
    *addrlen = 0;
  return 0;
}

static ssize_t recvfrom_with_addr(int fd, void *restrict buf, size_t clamped,
                                  int flags, struct sockaddr *restrict src_addr,
                                  socklen_t *restrict addrlen) {
  int can_defer = __waffle_signal_defer_enter && __waffle_signal_defer_exit;
  for (;;) {
    if (can_defer)
      __waffle_signal_defer_enter();
    struct received got;
    ssize_t n = receive_from(fd, buf, clamped, flags, &got);
    int saved = errno;
    int dec_err = n >= 0 ? store_source(fd, &got, src_addr, addrlen) : 0;
    if (dec_err != 0) {
      n = -1;
      saved = dec_err;
    }
    int restart = can_defer ? __waffle_signal_defer_exit() : 0;
    errno = saved;
    if (n < 0 && saved == EINTR && restart == 1 &&
        !__waffle_cancel_interrupts())
      continue;
    if (n < 0)
      return fail_ssize((uint32_t)saved);
    return n;
  }
}

static ssize_t recvfrom_point(int fd, void *restrict buf, size_t len, int flags,
                              struct sockaddr *restrict src_addr,
                              socklen_t *restrict addrlen) {
  if (src_addr != NULL) {
    if (!valid_user_span(addrlen, sizeof(*addrlen)))
      return fail_ssize(EFAULT);
    if (!valid_user_span(src_addr, *addrlen))
      return fail_ssize(EFAULT);
  }
  size_t clamped = len > (size_t)SSIZE_MAX ? (size_t)SSIZE_MAX : len;
  if (src_addr != NULL)
    return recvfrom_with_addr(fd, buf, clamped, flags, src_addr, addrlen);
  return recv_impl(fd, buf, clamped, flags);
}

ssize_t recvfrom(int fd, void *restrict buf, size_t len, int flags,
                 struct sockaddr *restrict src_addr,
                 socklen_t *restrict addrlen) {
  int outer = __waffle_cancel_point_enter();
  return __waffle_cancel_point_finish(
      outer, recvfrom_point(fd, buf, len, flags, src_addr, addrlen));
}

static int compute_iov_total(const struct iovec *iov, int iovlen,
                             size_t *out_total) {
  size_t total = 0;
  for (int i = 0; i < iovlen; i++) {
    if (iov[i].iov_len > (size_t)SSIZE_MAX - total)
      return EINVAL;
    total += iov[i].iov_len;
  }
  for (int i = 0; i < iovlen; i++) {
    if (!valid_user_span(iov[i].iov_base, iov[i].iov_len))
      return EFAULT;
  }
  *out_total = total;
  return 0;
}

static void gather_iovecs(uint8_t *dst, const struct iovec *iov, int iovlen) {
  size_t offset = 0;
  for (int i = 0; i < iovlen; i++) {
    if (iov[i].iov_len == 0)
      continue;
    memcpy(dst + offset, iov[i].iov_base, iov[i].iov_len);
    offset += iov[i].iov_len;
  }
}

static void scatter_iovecs(const struct iovec *iov, int iovlen,
                           const uint8_t *src, size_t rem) {
  size_t offset = 0;
  for (int i = 0; i < iovlen && rem > 0; i++) {
    size_t take = iov[i].iov_len < rem ? iov[i].iov_len : rem;
    if (take == 0)
      continue;
    memcpy(iov[i].iov_base, src + offset, take);
    offset += take;
    rem -= take;
  }
}

// Flatten all SCM_RIGHTS records in order before attempting any I/O.
static int collect_rights(const struct msghdr *msg, int32_t *fds,
                          uint32_t *count) {
  if (!valid_user_span(msg->msg_control, msg->msg_controllen))
    return EFAULT;
  struct cmsghdr *cmsg = CMSG_FIRSTHDR(msg);
  if (!cmsg && msg->msg_controllen != 0)
    return EINVAL;
  for (; cmsg; cmsg = CMSG_NXTHDR(msg, cmsg)) {
    size_t offset = (uintptr_t)cmsg - (uintptr_t)msg->msg_control;
    struct cmsghdr header;
    memcpy(&header, cmsg, sizeof(header));
    if (header.cmsg_len < CMSG_LEN(0) ||
        header.cmsg_len > msg->msg_controllen - offset ||
        header.cmsg_level != SOL_SOCKET || header.cmsg_type != SCM_RIGHTS)
      return EINVAL;
    size_t bytes = header.cmsg_len - CMSG_LEN(0);
    if (bytes % sizeof(int) || bytes / sizeof(int) > SCM_MAX_FD - *count)
      return EINVAL;
    if (bytes > 0)
      memcpy(fds + *count, CMSG_DATA(cmsg), bytes);
    *count += bytes / sizeof(int);
  }
  return 0;
}

static ssize_t send_msg_buffer(int fd, const struct msghdr *msg, const void *buf,
                               size_t len, int flags, const int32_t *fds,
                               uint32_t count) {
  uint8_t wire[WIRE_ADDR_BUF_LEN];
  uint32_t wire_len = 0;
  if (msg->msg_name != NULL) {
    // sendmsg clamps the length where sendto rejects an oversized address.
    socklen_t namelen = msg->msg_namelen;
    if (namelen > sizeof(struct sockaddr_storage))
      namelen = sizeof(struct sockaddr_storage);
    int err = encode_destination(fd, msg->msg_name, namelen, wire, &wire_len);
    if (err != 0)
      return fail_ssize((uint32_t)err);
  }
  uint32_t written = 0;
  const uint8_t *name = wire_len ? wire : NULL;
  uint32_t rc = WAFFLE_CANCEL_WINDOW(
      EINTR,
      __waffle_rn_sendmsg((uint32_t)fd, buf, (uint32_t)len, (uint32_t)flags,
                          name, wire_len, fds, count, &written));
  return finish_send(rc, written);
}

static ssize_t send_msg_once(int fd, const struct msghdr *msg, size_t total,
                             int flags, const int32_t *fds, uint32_t count) {
  if (total == 0)
    return send_msg_buffer(fd, msg, "", 0, flags, fds, count);
  if (msg->msg_iovlen == 1)
    return send_msg_buffer(fd, msg, msg->msg_iov[0].iov_base, total, flags,
                           fds, count);

  uint8_t stack_buf[MSG_STACK_BUF_LEN];
  uint8_t *buf = total <= sizeof(stack_buf) ? stack_buf : malloc(total);
  if (buf == NULL)
    return fail_ssize(ENOMEM);
  gather_iovecs(buf, msg->msg_iov, msg->msg_iovlen);
  ssize_t n = send_msg_buffer(fd, msg, buf, total, flags, fds, count);
  int saved = errno;
  if (buf != stack_buf)
    free(buf);
  errno = saved;
  return n;
}

static ssize_t sendmsg_point(int fd, const struct msghdr *msg, int flags) {
  if (!valid_user_span(msg, sizeof(*msg)))
    return fail_ssize(EFAULT);
  int32_t fds[SCM_MAX_FD];
  uint32_t count = 0;
  int err = collect_rights(msg, fds, &count);
  if (err != 0)
    return fail_ssize((uint32_t)err);
  if (msg->msg_iovlen < 0)
    return fail_ssize(EINVAL);
  if (msg->msg_iovlen > IOV_MAX)
    return fail_ssize(EMSGSIZE);
  if (!valid_user_span(msg->msg_iov,
                       (size_t)msg->msg_iovlen * sizeof(struct iovec)))
    return fail_ssize(EFAULT);
  size_t total = 0;
  err = compute_iov_total(msg->msg_iov, msg->msg_iovlen, &total);
  if (err != 0)
    return fail_ssize((uint32_t)err);
  if (fd < 0)
    return fail_ssize(EBADF);
  // An oversized datagram fails before anything is allocated or gathered.
  if (total > WIRE_DATAGRAM_MAX && is_datagram(fd))
    return fail_ssize(EMSGSIZE);
  int can_defer = __waffle_signal_defer_enter && __waffle_signal_defer_exit;
  for (;;) {
    if (can_defer)
      __waffle_signal_defer_enter();
    ssize_t n = send_msg_once(fd, msg, total, flags, fds, count);
    int saved = errno;
    int restart = can_defer ? __waffle_signal_defer_exit() : 0;
    errno = saved;
    if (n < 0 && saved == EINTR && restart == 1 &&
        !__waffle_cancel_interrupts())
      continue;
    if (n < 0)
      return fail_ssize((uint32_t)saved);
    return n;
  }
}

ssize_t sendmsg(int fd, const struct msghdr *msg, int flags) {
  int outer = __waffle_cancel_point_enter();
  return __waffle_cancel_point_finish(outer, sendmsg_point(fd, msg, flags));
}

static uint32_t rights_capacity(const struct msghdr *msg) {
  if (!msg->msg_control || msg->msg_controllen < CMSG_SPACE(sizeof(int)))
    return 0;
  size_t cap = (msg->msg_controllen - CMSG_LEN(0)) / sizeof(int);
  return cap < SCM_MAX_FD ? cap : SCM_MAX_FD;
}

static void store_rights(struct msghdr *msg, const int32_t *fds, uint32_t count) {
  if (count == 0) {
    msg->msg_controllen = 0;
    return;
  }
  size_t bytes = count * sizeof(int);
  struct cmsghdr header = {CMSG_LEN(bytes), SOL_SOCKET, SCM_RIGHTS};
  size_t space = CMSG_SPACE(bytes);
  if (space > msg->msg_controllen)
    space = msg->msg_controllen;
  unsigned char *control = msg->msg_control;
  memcpy(control, &header, sizeof(header));
  memcpy(CMSG_DATA(control), fds, bytes);
  memset(control + header.cmsg_len, 0, space - header.cmsg_len);
  msg->msg_controllen = space;
}

// Always request message flags, even when no rights fit. A stream reports
// no source and leaves msg_name and msg_namelen untouched.
static ssize_t receive_msg(int fd, void *buf, size_t len, int flags,
                           struct msghdr *msg) {
  if (fd < 0)
    return fail_ssize(EBADF);
  struct received got;
  got.wire_len = sizeof(got.wire);
  got.flags = 0;
  int32_t fds[SCM_MAX_FD];
  // A direct iovec may overlap the caller's msghdr. Keep the validated
  // output spans intact while the host writes the payload.
  struct msghdr output = *msg;
  uint32_t cap = rights_capacity(&output);
  uint32_t count = 0;
  uint32_t read_len = 0;
  uint32_t rc = WAFFLE_CANCEL_WINDOW(
      EINTR, __waffle_rn_recvmsg((uint32_t)fd, buf, (uint32_t)len,
                                 (uint32_t)flags, got.wire, &got.wire_len, fds,
                                 cap, &read_len, &got.flags, &count));
  if (rc != 0)
    return fail_ssize(rc);
  if (count > cap)
    return fail_ssize(EIO);
  msg->msg_flags = (int)got.flags;
  store_rights(&output, fds, count);
  msg->msg_controllen = output.msg_controllen;
  if (output.msg_name == NULL || got.wire_len == 0)
    return (ssize_t)read_len;
  if (got.wire_len > sizeof(got.wire))
    got.wire_len = sizeof(got.wire);
  int dec_err = decode_sockaddr(got.wire, got.wire_len, output.msg_name,
                                &output.msg_namelen);
  if (dec_err != 0)
    return fail_ssize((uint32_t)dec_err);
  msg->msg_namelen = output.msg_namelen;
  return (ssize_t)read_len;
}

static ssize_t recvmsg_direct(int fd, void *buf, size_t len, int flags,
                              struct msghdr *msg) {
  int can_defer = __waffle_signal_defer_enter && __waffle_signal_defer_exit;
  for (;;) {
    if (can_defer)
      __waffle_signal_defer_enter();
    ssize_t n = receive_msg(fd, buf, len, flags, msg);
    int saved = errno;
    int restart = can_defer ? __waffle_signal_defer_exit() : 0;
    errno = saved;
    if (n < 0 && saved == EINTR && restart == 1 &&
        !__waffle_cancel_interrupts())
      continue;
    if (n < 0)
      return fail_ssize((uint32_t)saved);
    return n;
  }
}

static ssize_t recvmsg_point(int fd, struct msghdr *msg, int flags) {
  if (!valid_user_span(msg, sizeof(*msg)))
    return fail_ssize(EFAULT);
  if (!valid_user_span(msg->msg_control, msg->msg_controllen))
    return fail_ssize(EFAULT);
  if (msg->msg_iovlen < 0)
    return fail_ssize(EINVAL);
  if (msg->msg_iovlen > IOV_MAX)
    return fail_ssize(EMSGSIZE);
  if (msg->msg_name != NULL && !valid_user_span(msg->msg_name, msg->msg_namelen))
    return fail_ssize(EFAULT);
  if (msg->msg_iovlen == 0) {
    uint8_t dummy = 0;
    return recvmsg_direct(fd, &dummy, 0, flags, msg);
  }
  if (!valid_user_span(msg->msg_iov,
                       (size_t)msg->msg_iovlen * sizeof(struct iovec)))
    return fail_ssize(EFAULT);
  size_t total = 0;
  int err = compute_iov_total(msg->msg_iov, msg->msg_iovlen, &total);
  if (err != 0)
    return fail_ssize((uint32_t)err);
  if (total == 0) {
    uint8_t dummy = 0;
    return recvmsg_direct(fd, &dummy, 0, flags, msg);
  }
  if (msg->msg_iovlen == 1)
    return recvmsg_direct(fd, msg->msg_iov[0].iov_base,
                          msg->msg_iov[0].iov_len, flags, msg);
  int can_defer = __waffle_signal_defer_enter && __waffle_signal_defer_exit;
  for (;;) {
    struct iovec iov_stack[16];
    uint8_t stack_buf[MSG_STACK_BUF_LEN];
    int iovlen = msg->msg_iovlen;
    if (can_defer)
      __waffle_signal_defer_enter();
    struct iovec *iov_snap =
        iovlen <= 16 ? iov_stack
                     : malloc((size_t)iovlen * sizeof(struct iovec));
    if (iov_snap == NULL) {
      if (can_defer)
        (void)__waffle_signal_defer_exit();
      return fail_ssize(ENOMEM);
    }
    memcpy(iov_snap, msg->msg_iov, (size_t)iovlen * sizeof(struct iovec));
    uint8_t *buf = total <= sizeof(stack_buf) ? stack_buf : malloc(total);
    if (buf == NULL) {
      if (iov_snap != iov_stack)
        free(iov_snap);
      if (can_defer)
        (void)__waffle_signal_defer_exit();
      return fail_ssize(ENOMEM);
    }
    ssize_t n = receive_msg(fd, buf, total, flags, msg);
    int saved = errno;
    // With MSG_TRUNC, n is the datagram's full length: scatter only what was copied.
    if (n > 0) {
      size_t copied = (size_t)n < total ? (size_t)n : total;
      scatter_iovecs(iov_snap, iovlen, buf, copied);
    }
    if (buf != stack_buf)
      free(buf);
    if (iov_snap != iov_stack)
      free(iov_snap);
    int restart = can_defer ? __waffle_signal_defer_exit() : 0;
    errno = saved;
    if (n < 0 && saved == EINTR && restart == 1 &&
        !__waffle_cancel_interrupts())
      continue;
    if (n < 0)
      return fail_ssize((uint32_t)saved);
    return n;
  }
}

ssize_t recvmsg(int fd, struct msghdr *msg, int flags) {
  int outer = __waffle_cancel_point_enter();
  return __waffle_cancel_point_finish(outer, recvmsg_point(fd, msg, flags));
}

int shutdown(int fd, int how) {
  if (fd < 0)
    return fail(EBADF);
  uint32_t rc = __waffle_rn_shutdown((uint32_t)fd, (uint32_t)how);
  return rc == 0 ? 0 : fail(rc);
}
