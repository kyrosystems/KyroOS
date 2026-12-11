#include "ipv6_autoconf.h"
#include "kstring.h"

static uint32_t get32(const uint8_t *p) {
    return (uint32_t)p[0]<<24 | (uint32_t)p[1]<<16 | (uint32_t)p[2]<<8 | p[3];
}

static uint64_t deadline(uint64_t now, uint32_t seconds) {
    return seconds==UINT32_MAX ? UINT64_MAX : now+(uint64_t)seconds*IP6_TICKS_PER_SECOND;
}

uint32_t ipv6_lifetime(uint64_t until, uint64_t now) {
    if (until==UINT64_MAX) return UINT32_MAX;
    if (until<=now) return 0;
    return (until-now+IP6_TICKS_PER_SECOND-1)/IP6_TICKS_PER_SECOND;
}

const struct ra_router *ipv6_ra_gateway(const struct ipv6_autoconf *ra, uint64_t now) {
    const struct ra_router *best=NULL;
    for (unsigned i=0; i<IP6_RA_ENTRIES; i++) {
        const struct ra_router *r=&ra->routers[i];
        if (r->until>now && (!best || r->preference>best->preference)) best=r;
    }
    return best;
}

static bool matches(const uint8_t *a, const uint8_t *b, unsigned bits) {
    unsigned bytes=bits/8, tail=bits%8;
    return !memcmp(a,b,bytes) && (!tail || !((a[bytes]^b[bytes]) >> (8-tail)));
}

int ipv6_ra_prefix(const struct ipv6_autoconf *ra, const uint8_t *to, uint64_t now) {
    int longest=-1;
    for (unsigned i=0; i<IP6_RA_ENTRIES; i++) {
        const struct ra_prefix *p=&ra->prefixes[i];
        if (p->until>now && p->bits>longest && matches(to,p->network,p->bits)) longest=p->bits;
    }
    return longest;
}

static void router_update(struct ipv6_autoconf *ra, const uint8_t *src, uint64_t now,
                          uint16_t lifetime, unsigned flags) {
    struct ra_router *slot=NULL;
    for (unsigned i=0; i<IP6_RA_ENTRIES; i++) {
        struct ra_router *r=&ra->routers[i];
        if (r->until>now && !memcmp(r->ip,src,16)) { slot=r; break; }
        if (!slot && r->until<=now) slot=r;
    }
    if (!slot) return;
    memcpy(slot->ip,src,16);
    unsigned pref=(flags>>3)&3;
    slot->preference=pref==1 ? 1 : pref==3 ? -1 : 0;
    slot->until=deadline(now,lifetime);
}

static void onlink_update(struct ipv6_autoconf *ra, const uint8_t *network, unsigned bits,
                          uint64_t until, uint64_t now) {
    struct ra_prefix *slot=NULL;
    for (unsigned i=0; i<IP6_RA_ENTRIES; i++) {
        struct ra_prefix *p=&ra->prefixes[i];
        if (p->until>now && p->bits==bits && matches(p->network,network,bits)) { slot=p; break; }
        if (!slot && p->until<=now) slot=p;
    }
    if (!slot) return;
    memcpy(slot->network,network,16);
    slot->bits=bits;
    slot->until=until;
}

/* The caller validates the entire option list before changing interface state.
   Track L and A independently. A received A bit never creates an on-link route. */
void ipv6_ra_update(struct ipv6_autoconf *ra, const uint8_t *src, const uint8_t *iid,
                    const uint8_t *body, size_t n, uint64_t now) {
    router_update(ra,src,now,(uint16_t)body[6]<<8|body[7],body[5]);
    for (size_t pos=16; pos<n; pos+=(size_t)body[pos+1]*8) {
        const uint8_t *p=body+pos;
        if (p[0]!=3 || p[1]!=4) continue;
        const uint8_t *network=p+16;
        unsigned bits=p[2];
        if (!bits || bits>128 || ((network[0]&0xe0)!=0x20 && (network[0]&0xfe)!=0xfc))
            continue;
        uint32_t valid=get32(p+4), preferred=get32(p+8);
        uint64_t until=deadline(now,valid);
        if (p[3]&0x80) onlink_update(ra,network,bits,until,now);
        if (!(p[3]&0x40) || bits!=64 || preferred>valid) continue;
        if (ra->valid<=now) {
            if (!valid) continue;
            memcpy(ra->address,network,8);
            memcpy(ra->address+8,iid,8);
            ra->valid=until;
        } else {
            if (memcmp(ra->address,network,8)) continue;
            /* RFC 4862 section 5.5.3(e), unauthenticated advertisement. */
            uint64_t two_hours=deadline(now,7200);
            if (valid>7200 || until>ra->valid) ra->valid=until;
            else if (ra->valid>two_hours) ra->valid=two_hours;
        }
        ra->preferred=deadline(now,preferred);
    }
}
