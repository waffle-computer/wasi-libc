#define _GNU_SOURCE
#include <errno.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <stdlib.h>
#include <string.h>

// Waffle's guest link is fixed. Neither bind aliases nor an egress grant
// change its addresses. Keep all writable data in the caller's allocation.
struct loopback {
  struct ifaddrs ipv4, ipv6;
  struct sockaddr_in addr4, mask4;
  struct sockaddr_in6 addr6, mask6;
  char name4[IF_NAMESIZE], name6[IF_NAMESIZE];
};

int getifaddrs(struct ifaddrs **out) {
  struct loopback *link = calloc(1, sizeof *link);
  if (!link) {
    *out = NULL;
    errno = ENOMEM;
    return -1;
  }

  const unsigned flags = IFF_UP | IFF_LOOPBACK | IFF_RUNNING;
  link->ipv4.ifa_next = &link->ipv6;
  link->ipv4.ifa_flags = flags;
  link->ipv4.ifa_name = strcpy(link->name4, "lo");
  link->ipv4.ifa_addr = (struct sockaddr *)&link->addr4;
  link->ipv4.ifa_netmask = (struct sockaddr *)&link->mask4;
  link->addr4.sin_family = AF_INET;
  link->addr4.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  link->mask4.sin_family = AF_INET;
  link->mask4.sin_addr.s_addr = htonl(IN_CLASSA_NET);

  link->ipv6.ifa_flags = flags;
  link->ipv6.ifa_name = strcpy(link->name6, "lo");
  link->ipv6.ifa_addr = (struct sockaddr *)&link->addr6;
  link->ipv6.ifa_netmask = (struct sockaddr *)&link->mask6;
  link->addr6.sin6_family = AF_INET6;
  link->addr6.sin6_addr = in6addr_loopback;
  link->mask6.sin6_family = AF_INET6;
  memset(&link->mask6.sin6_addr, 0xff, sizeof link->mask6.sin6_addr);

  *out = &link->ipv4;
  return 0;
}
