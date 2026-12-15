#ifndef __wasilibc___header_sys_socket_h
#define __wasilibc___header_sys_socket_h

#include <__struct_msghdr.h>
#include <__struct_sockaddr.h>
#include <__struct_sockaddr_storage.h>

#include <wasi/version.h>

#define SHUT_RD 1
#define SHUT_WR 2
#define SHUT_RDWR (SHUT_RD | SHUT_WR)

#if defined(__wasip1__)
#include <stddef.h>
#include <stdint.h>
#include <wasi/api.h>

struct cmsghdr {
  socklen_t cmsg_len;
  int cmsg_level;
  int cmsg_type;
};

#define SCM_RIGHTS 0x01
#define CMSG_ALIGN(len) (((len) + sizeof(size_t) - 1) & ~(sizeof(size_t) - 1))
#define CMSG_LEN(len) (CMSG_ALIGN(sizeof(struct cmsghdr)) + (len))
#define CMSG_SPACE(len) CMSG_LEN(CMSG_ALIGN(len))
#define CMSG_DATA(cmsg) ((unsigned char *)(cmsg) + CMSG_LEN(0))
#define CMSG_FIRSTHDR(msg)                                                     \
  ((msg)->msg_controllen >= sizeof(struct cmsghdr)                             \
       ? (struct cmsghdr *)(msg)->msg_control                                  \
       : (struct cmsghdr *)0)
#define CMSG_NXTHDR(msg, cmsg) __wasilibc_cmsg_nxthdr((msg), (cmsg))

static __inline struct cmsghdr *
__wasilibc_cmsg_nxthdr(const struct msghdr *__msg, const struct cmsghdr *__cmsg) {
  uintptr_t __base = (uintptr_t)__msg->msg_control;
  uintptr_t __pos = (uintptr_t)__cmsg;
  size_t __size = __msg->msg_controllen;
  size_t __left;
  socklen_t __len;
  if (!__base || __size < sizeof(*__cmsg) || __size - 1 > UINTPTR_MAX - __base ||
      __pos < __base || __pos - __base > __size)
    return NULL;
  __left = __size - (__pos - __base);
  if (__left < sizeof(*__cmsg))
    return NULL;

  /* Reserve a complete next header before rounding, so alignment cannot
   * wrap and a final header with an empty payload still fits. */
  __builtin_memcpy(&__len, __cmsg, sizeof(__len));
  __left -= sizeof(*__cmsg);
  if (__len < sizeof(*__cmsg) || __len > __left || CMSG_ALIGN(__len) > __left)
    return NULL;
  return (struct cmsghdr *)(__pos + CMSG_ALIGN(__len));
}

#define MSG_CTRUNC 0x0008
#define MSG_CMSG_CLOEXEC 0x40000000
#define MSG_PEEK __WASI_RIFLAGS_RECV_PEEK
#define MSG_WAITALL __WASI_RIFLAGS_RECV_WAITALL
/* C's MSG_TRUNC, distinct from MSG_PEEK. Raw sock_recv keeps reporting WASI's
 * __WASI_ROFLAGS_RECV_DATA_TRUNCATED (1); libc converts where it exposes msg_flags. */
#define MSG_TRUNC 0x0020
#define MSG_DONTWAIT 0x0040
#define MSG_NOSIGNAL 0x4000

#define SOL_IP 0
#define SOL_TCP 6
#define SOL_UDP 17
#define SOL_IPV6 41

#define SOMAXCONN 128

#define SO_REUSEADDR 2
#define SO_ERROR 4
#define SO_BROADCAST 6
#define SO_SNDBUF 7
#define SO_RCVBUF 8
#define SO_KEEPALIVE 9
#define SO_LINGER 13
#define SO_PEERCRED 17
#define SO_ACCEPTCONN 30
#define SO_PROTOCOL 38
#define SO_DOMAIN 39

#define SO_RCVTIMEO 20
#define SO_SNDTIMEO 21
#elif defined(__wasip2__) || defined(__wasip3__) || defined(__webp2__)
#define MSG_DONTWAIT 0x0040
#define MSG_NOSIGNAL 0x4000
#define MSG_PEEK 0x0002
#define MSG_WAITALL 0x0100
#define MSG_TRUNC 0x0020

#define SOL_IP 0
#define SOL_TCP 6
#define SOL_UDP 17
#define SOL_IPV6 41

#define SOMAXCONN 128

#define SO_REUSEADDR 2
#define SO_ERROR 4
#define SO_SNDBUF 7
#define SO_RCVBUF 8
#define SO_KEEPALIVE 9
#define SO_ACCEPTCONN 30
#define SO_PROTOCOL 38
#define SO_DOMAIN 39

#if __LONG_MAX == 0x7fffffff
#define SO_RCVTIMEO 66
#define SO_SNDTIMEO 67
#else
#define SO_RCVTIMEO 20
#define SO_SNDTIMEO 21
#endif

#else
#error "Unknown WASI version"
#endif

#define SOCK_DGRAM 5
#define SOCK_STREAM 6

#define SOCK_NONBLOCK (0x00004000)
#define SOCK_CLOEXEC (0x00002000)

#define SOL_SOCKET 0x7fffffff

#define SO_TYPE 3

#define PF_UNSPEC 0
#define PF_INET 1
#define PF_INET6 2
#define PF_UNIX 3
#define PF_LOCAL PF_UNIX

#define AF_UNSPEC PF_UNSPEC
#define AF_INET PF_INET
#define AF_INET6 PF_INET6
#define AF_UNIX PF_UNIX
#define AF_LOCAL PF_LOCAL

#ifdef __cplusplus
extern "C" {
#endif

#ifdef __cplusplus
}
#endif

#endif
