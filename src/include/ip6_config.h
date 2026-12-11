#ifndef KYRO_IP6_CONFIG_H
#define KYRO_IP6_CONFIG_H

#include <stdint.h>

/* Native ioctls on AF_INET6 sockets. Mutations require effective UID 0. */
#define IP6_GET_CONFIG 0x6930
#define IP6_SET_ADDR   0x6931
#define IP6_SET_VIA    0x6932
#define IP6_SET_FORWARD 0x6933
#define IP6_GET_ROUTE 0x6934
#define IP6_SET_ROUTE 0x6935
#define IP6_DEL_ROUTE 0x6936
#define IP6_GET_AUTO 0x6937
#define IP6_SET_AUTO 0x6938
#define IP6_GET_ADVERT 0x6939
#define IP6_START_ADVERT 0x693a
#define IP6_STOP_ADVERT 0x693b
#define IP6_ROUTE_SLOTS 8

enum ip6_addr_state { IP6_NONE, IP6_TENTATIVE, IP6_READY, IP6_DUPLICATE };
struct ip6_config {
    uint32_t scope, slot;
    uint8_t address[16], gateway[16], link_local[16];
    uint8_t prefix_len, forwarding, address_state, link_state;
};

struct ip6_auto_info {
    uint32_t scope;
    uint8_t enabled, slaac, deprecated, reserved;
    uint32_t preferred_seconds, valid_seconds, router_seconds;
    uint8_t router[16];
};

#endif
