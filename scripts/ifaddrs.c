#define _GNU_SOURCE
#include <assert.h>
#include <errno.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <stdlib.h>
#include <string.h>
#ifdef CHECK_THREADS
#include <pthread.h>
#endif

#ifdef SOCKET_PROFILE
static void check_record(const struct ifaddrs *item, int family) {
  assert(!strcmp(item->ifa_name, "lo"));
  assert(item->ifa_flags == (IFF_UP | IFF_LOOPBACK | IFF_RUNNING));
  assert(item->ifa_addr->sa_family == family);
  assert(item->ifa_netmask->sa_family == family);
  assert(!item->ifa_broadaddr && !item->ifa_dstaddr && !item->ifa_data);
}

static void check_list(const struct ifaddrs *list) {
  check_record(list, AF_INET);
  const struct sockaddr_in *v4 = (const struct sockaddr_in *)list->ifa_addr;
  const struct sockaddr_in *mask4 = (const struct sockaddr_in *)list->ifa_netmask;
  assert(!v4->sin_port && !mask4->sin_port);
  assert(ntohl(v4->sin_addr.s_addr) == INADDR_LOOPBACK);
  assert(ntohl(mask4->sin_addr.s_addr) == 0xff000000);

  const struct ifaddrs *next = list->ifa_next;
  check_record(next, AF_INET6);
  assert(!next->ifa_next);
  const struct sockaddr_in6 *v6 = (const struct sockaddr_in6 *)next->ifa_addr;
  const struct sockaddr_in6 *mask6 = (const struct sockaddr_in6 *)next->ifa_netmask;
  assert(!v6->sin6_port && !v6->sin6_flowinfo && !v6->sin6_scope_id);
  assert(!mask6->sin6_port && !mask6->sin6_flowinfo && !mask6->sin6_scope_id);
  assert(IN6_IS_ADDR_LOOPBACK(&v6->sin6_addr));
  for (size_t i = 0; i < sizeof mask6->sin6_addr.s6_addr; i++)
    assert(mask6->sin6_addr.s6_addr[i] == 0xff);
}

static void *snapshot(void *unused) {
  struct ifaddrs *list;
  assert(!getifaddrs(&list));
  check_list(list);
  return list;
}

static void check_ownership(void) {
#ifdef CHECK_THREADS
  pthread_t peer;
  assert(!pthread_create(&peer, NULL, snapshot, NULL));
#endif
  struct ifaddrs *first = snapshot(NULL);
#ifdef CHECK_THREADS
  void *result;
  assert(!pthread_join(peer, &result));
  struct ifaddrs *other = result;
#else
  struct ifaddrs *other = snapshot(NULL);
#endif
  assert(first != other);
  first->ifa_name[0] = 'x';
  first->ifa_addr->sa_family = AF_UNSPEC;
  first->ifa_next->ifa_netmask->sa_family = AF_UNSPEC;
  first->ifa_next = NULL;
  freeifaddrs(first);
  check_list(other);
  freeifaddrs(other);
}

#ifdef REFUSE_ALLOCATION
static int refuse;
void *__real_calloc(size_t, size_t);
void *__wrap_calloc(size_t count, size_t size) {
  if (!refuse) return __real_calloc(count, size);
  refuse = 0;
  return NULL;
}
#endif
#endif

int main(void) {
  freeifaddrs(NULL);
#ifdef SOCKET_PROFILE
  check_ownership();
#endif
#if !defined(SOCKET_PROFILE) || defined(REFUSE_ALLOCATION)
  struct ifaddrs sentinel, *list = &sentinel;
  errno = 0;
#ifdef REFUSE_ALLOCATION
  refuse = 1;
  assert(getifaddrs(&list) == -1 && errno == ENOMEM && !refuse);
#else
  assert(getifaddrs(&list) == -1 && errno == ENOSYS);
#endif
  assert(list == NULL);
#endif
  return 0;
}
