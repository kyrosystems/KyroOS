#ifndef KYRO_IPV6_H
#define KYRO_IPV6_H

#include "socket.h"
#include "ip6_config.h"

int ipv6_auto_config(int request, struct ip6_auto_info *info);
int ipv6_config(int request, struct ip6_config *config);

void ipv6_attach(net_dev_t *dev);
void ipv6_poll(net_dev_t *dev);
void ipv6_receive(net_dev_t *dev, const uint8_t *frame, size_t size);
int ipv6_bind_addr(sockaddr_in6_t *addr);
int ipv6_route(sockaddr_in6_t *src, sockaddr_in6_t *dst, net_dev_t **out);
int ipv6_udp_send(net_dev_t *dev, const sockaddr_in6_t *src, const sockaddr_in6_t *dst,
                  const void *data, size_t len);

#endif
