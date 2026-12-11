#ifndef KYRO_IPV6_AUTOCONF_H
#define KYRO_IPV6_AUTOCONF_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define IP6_RA_ENTRIES 4
#define IP6_TICKS_PER_SECOND 100u
struct ra_router {
    uint8_t ip[16];
    int preference;
    uint64_t until;
};
struct ra_prefix {
    uint8_t network[16], bits;
    uint64_t until;
};
struct ipv6_autoconf {
    struct ra_router routers[IP6_RA_ENTRIES];
    struct ra_prefix prefixes[IP6_RA_ENTRIES];
    uint8_t address[16];
    uint64_t preferred, valid;
};

/* All deadlines use the monotonic PIT clock, independently of UTC. */
void ipv6_ra_update(struct ipv6_autoconf *ra, const uint8_t *src, const uint8_t *iid,
                    const uint8_t *body, size_t n, uint64_t now);
const struct ra_router *ipv6_ra_gateway(const struct ipv6_autoconf *ra, uint64_t now);
int ipv6_ra_prefix(const struct ipv6_autoconf *ra, const uint8_t *to, uint64_t now);
uint32_t ipv6_lifetime(uint64_t deadline, uint64_t now);

#endif
