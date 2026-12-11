// IPv6 Ethernet host and static router. Interface and neighbor state is protected by lock6.
#include "ipv6.h"
#include "ipv6_autoconf.h"
#include "errno.h"
#include "heap.h"
#include "isr.h"
#include "kstring.h"
#include "log.h"
#include "spinlock.h"

#define IP6_MTU 1500
#define IP6_PAYLOAD (IP6_MTU - 40)
#define ICMP6 58
#define RS 133
#define RA 134
#define NS 135
#define NA 136
#define SECOND IP6_TICKS_PER_SECOND
#define NEIGHBORS 8

// Each incomplete entry owns one complete IPv6 packet until resolution or timeout.
// Never retain userspace pointers across an asynchronous NDP exchange.
typedef struct {
    uint8_t ip[16], mac[6];
    uint64_t deadline;
    unsigned probes;
    uint16_t size;
    uint8_t packet[IP6_MTU];
    bool transit;
} neighbor_t;

typedef struct {
    uint8_t prefix[16], gateway[16], bits;
} route_t;

struct advertising {
    bool active, announced;
    unsigned initial, withdrawals;
    uint64_t last, next;
    uint32_t seed;
    uint8_t prefix[16];
};

struct ipv6_if {
    uint32_t scope;
    uint8_t addr[16];
    enum { NEW, TENTATIVE, READY, DUPLICATE } state;
    uint8_t address[16], gateway[16], prefix_len;
    enum ip6_addr_state address_state;
    uint64_t address_deadline;
    uint64_t deadline;
    neighbor_t neighbors[NEIGHBORS];
    route_t routes[IP6_ROUTE_SLOTS];
    struct ipv6_autoconf learned;
    bool auto_disabled, automatic, had_router;
    unsigned solicitations;
    uint64_t next_solicit;
    struct advertising advert;
};

static spinlock_t lock6;
static uint32_t next_scope = 1;
static bool forwarding;
static const uint8_t unspecified[16], loop[16] = {[15]=1};
static const uint8_t all_nodes[16] = {0xff, 2, [15]=1};
static const uint8_t all_routers[16] = {0xff, 2, [15]=2};

static bool same(const uint8_t *a, const uint8_t *b) { return !memcmp(a,b,16); }
static bool link_local(const uint8_t *a) { return a[0]==0xfe && (a[1]&0xc0)==0x80; }
static uint16_t get16(const uint8_t *p) { return ((uint16_t)p[0]<<8) | p[1]; }
static void put16(uint8_t *p, uint16_t n) { p[0]=n>>8; p[1]=n; }

static void solicited_node(const uint8_t *target, uint8_t *group) {
    memset(group,0,16);
    group[0]=0xff;
    group[1]=2;
    group[11]=1;
    group[12]=0xff;
    memcpy(group+13,target+13,3);
}

static uint16_t checksum(const uint8_t *src, const uint8_t *dst, uint8_t protocol,
                         const uint8_t *body, size_t n) {
    uint32_t sum = n + protocol;
    for (unsigned i=0; i<16; i+=2) sum += get16(src+i) + get16(dst+i);
    while (n>=2) {
        sum += get16(body);
        body += 2;
        n -= 2;
    }
    if (n) sum += (uint16_t)body[0]<<8;
    while (sum>>16) sum = (sum & 0xffff) + (sum>>16);
    return (uint16_t)~sum;
}

static bool routable(const uint8_t *ip) {
    return (ip[0] & 0xe0)==0x20 || (ip[0] & 0xfe)==0xfc;
}

static const uint8_t *default_gateway(const struct ipv6_if *f, uint64_t now) {
    if (!same(f->gateway,unspecified)) return f->gateway;
    const struct ra_router *r=ipv6_ra_gateway(&f->learned,now);
    return r ? r->ip : unspecified;
}

static bool prefix_match(const uint8_t *a, const uint8_t *b, unsigned bits) {
    unsigned bytes=bits/8, tail=bits%8;
    return !memcmp(a,b,bytes) && (!tail || !((a[bytes]^b[bytes]) >> (8-tail)));
}

static bool local_addr(const struct ipv6_if *iface, const uint8_t *ip) {
    return same(ip,iface->addr) ||
           (iface->address_state==IP6_READY && same(ip,iface->address));
}

/* Connected prefixes win ties with manually installed routes.
   The score also lets callers compare routes on different interfaces. */
static int lookup(const struct ipv6_if *f, const uint8_t *to, const uint8_t **hop) {
    *hop=to;
    if (link_local(to)) return same(to,f->addr) ? 260 : 1;
    if (!routable(to) || f->address_state!=IP6_READY) return -1;
    if (same(to,f->address)) return 260;
    uint64_t now=timer_get_ticks();
    int connected=ipv6_ra_prefix(&f->learned,to,now);
    if (!f->automatic && f->prefix_len>connected && prefix_match(to,f->address,f->prefix_len))
        connected=f->prefix_len;
    int score=connected<0 ? -1 : 2*connected+1;
    if (score<0) {
        *hop=default_gateway(f,now);
        if (!same(*hop,unspecified)) score=0;
    }
    for (unsigned i=0; i<IP6_ROUTE_SLOTS; ++i) {
        const route_t *r=&f->routes[i];
        if (r->bits && 2*r->bits>score && prefix_match(to,r->prefix,r->bits)) {
            score=2*r->bits;
            *hop=r->gateway;
        }
    }
    return score;
}

static void emit(net_dev_t *dev, const uint8_t *mac, const uint8_t *packet, size_t n) {
    uint8_t frame[14+IP6_MTU];
    if (n>IP6_MTU || (dev->mtu && n>dev->mtu)) { dev->tx_dropped++; return; }
    if (packet[24]==0xff) {
        frame[0]=frame[1]=0x33;
        memcpy(frame+2,packet+36,4);
    } else memcpy(frame,mac,6);
    memcpy(frame+6,dev->mac_addr,6);
    put16(frame+12,0x86dd);
    memcpy(frame+14,packet,n);
    dev->send_packet(dev,frame,14+n);
}

static void header(uint8_t *ip, const uint8_t *src, const uint8_t *dst,
                   uint8_t protocol, size_t n, unsigned hops) {
    memset(ip,0,4);
    ip[0]=0x60;
    put16(ip+4,n);
    ip[6]=protocol;
    ip[7]=hops;
    memcpy(ip+8,src,16);
    memcpy(ip+24,dst,16);
}

static void transmit_icmp(net_dev_t *dev, const uint8_t *src, const uint8_t *dst,
                          const uint8_t *mac, const uint8_t *body, size_t n) {
    uint8_t packet[IP6_MTU];
    header(packet,src,dst,ICMP6,n,(body[0]>=RS && body[0]<=NA) ? 255 : 64);
    memcpy(packet+40,body,n);
    put16(packet+42,0);
    put16(packet+42,checksum(src,dst,ICMP6,packet+40,n));
    emit(dev,mac,packet,n+40);
}

static void solicit(net_dev_t *dev, const uint8_t *target, bool dad) {
    uint8_t group[16], body[32] = {NS, [24]=1, 1};
    solicited_node(target,group);
    memcpy(body+8,target,16);
    memcpy(body+26,dev->mac_addr,6);
    transmit_icmp(dev,dad ? unspecified : dev->ip6->addr,group,NULL,body,dad ? 24 : 32);
}

void ipv6_attach(net_dev_t *dev) {
    dev->ip6 = NULL;
    if ((dev->flags & IFF_LOOPBACK) || !dev->send_packet || (dev->mtu && dev->mtu<1280)) return;
    struct ipv6_if *iface = kmalloc(sizeof(*iface));
    if (!iface) return;
    memset(iface,0,sizeof(*iface));
    iface->scope = next_scope++;
    uint8_t *addr=iface->addr;
    addr[0]=0xfe;
    addr[1]=0x80;
    memcpy(addr+8,dev->mac_addr,3);
    addr[8]^=2;
    addr[11]=0xff;
    addr[12]=0xfe;
    memcpy(addr+13,dev->mac_addr+3,3);
    dev->ip6 = iface;
}

static void sync_slaac(struct ipv6_if *f, uint64_t now) {
    if (!f->automatic && f->address_state!=IP6_NONE) return;
    if (f->learned.valid<=now) {
        if (!f->automatic) return;
        memset(f->address,0,16);
        f->address_state=IP6_NONE;
        f->prefix_len=0;
        f->automatic=false;
    } else {
        if (f->automatic && same(f->learned.address,f->address)) return;
        memcpy(f->address,f->learned.address,16);
        f->address_state=IP6_TENTATIVE;
        f->prefix_len=64;
        f->automatic=true;
    }
    f->address_deadline=0;
    memset(f->neighbors,0,sizeof(f->neighbors));
}

static void reset_discovery(struct ipv6_if *f) {
    memset(&f->learned,0,sizeof(f->learned));
    f->had_router=false;
    f->solicitations=0;
    f->next_solicit=0;
    sync_slaac(f,timer_get_ticks());
}

static void router_poll(net_dev_t *dev, uint64_t now) {
    struct ipv6_if *f=dev->ip6;
    if (forwarding || f->auto_disabled || f->state!=READY) return;
    sync_slaac(f,now);
    if (ipv6_ra_gateway(&f->learned,now)) {
        f->had_router=true;
        return;
    }
    if (f->had_router) {
        f->had_router=false;
        f->solicitations=0;
    }
    if (f->solicitations>=3 || f->next_solicit>now) return;
    uint8_t body[16]={RS,[8]=1,1};
    memcpy(body+10,dev->mac_addr,6);
    transmit_icmp(dev,f->addr,all_routers,NULL,body,sizeof(body));
    f->solicitations++;
    f->next_solicit=now+4*SECOND;
}

/* RFC 4861 all-nodes advertisements. Jitter needs decorrelation, not secret
   randomness. Seed the per-interface generator from its MAC and clock. */
static unsigned jitter(struct advertising *a, unsigned bound) {
    a->seed=a->seed*1664525u+1013904223u;
    return a->seed%bound;
}

static uint64_t multicast_time(const struct advertising *a, uint64_t desired) {
    uint64_t earliest=a->last ? a->last+3*SECOND : 0;
    return desired<earliest ? earliest : desired;
}

static void stop_advertising(struct ipv6_if *f, uint64_t now) {
    struct advertising *a=&f->advert;
    if (!a->active) return;
    a->active=false;
    a->withdrawals=a->announced ? 3 : 0;
    a->next=multicast_time(a,now);
}

static int start_advertising(net_dev_t *dev, uint64_t now) {
    struct ipv6_if *f=dev->ip6;
    struct advertising *a=&f->advert;
    if (!forwarding || !(dev->flags&IFF_UP) || f->state!=READY ||
        f->automatic || f->address_state!=IP6_READY || f->prefix_len!=64)
        return -EADDRNOTAVAIL;
    if (a->active) return 0;
    if (a->withdrawals && memcmp(f->address,a->prefix,8)) return -EAGAIN;
    memcpy(a->prefix,f->address,8);
    if (!a->seed) {
        a->seed=(uint32_t)now;
        for (unsigned i=0; i<6; i++) a->seed=a->seed*33+dev->mac_addr[i];
    }
    a->initial=3;
    a->announced=a->withdrawals!=0;
    a->withdrawals=0;
    a->active=true;
    a->next=multicast_time(a,now+jitter(a,SECOND/2+1));
    return 0;
}

static void advertise_poll(net_dev_t *dev, uint64_t now) {
    struct ipv6_if *f=dev->ip6;
    struct advertising *a=&f->advert;
    if ((!a->active && !a->withdrawals) || now<a->next || f->state!=READY) return;
    /* RA header, source link-layer address and autonomous on-link /64 PIO. */
    uint8_t body[56]={RA,[4]=64,[16]=1,1,[24]=3,4,64,0xc0};
    if (a->active) {
        put16(body+6,90);
        put16(body+30,3600); // Lower half of the 32-bit valid lifetime.
        put16(body+34,1800);
    }
    memcpy(body+18,dev->mac_addr,6);
    memcpy(body+40,a->prefix,16);
    transmit_icmp(dev,f->addr,all_nodes,NULL,body,sizeof(body));
    a->last=now;
    if (!a->active) {
        a->withdrawals--;
        a->next=now+3*SECOND;
    } else {
        a->announced=true;
        if (a->initial) a->initial--;
        unsigned low=a->initial ? 4*SECOND : 10*SECOND;
        unsigned high=a->initial ? 16*SECOND : 30*SECOND;
        a->next=now+low+jitter(a,high-low+1);
    }
}

void ipv6_poll(net_dev_t *dev) {
    struct ipv6_if *iface = dev->ip6;
    if (!iface || !(dev->flags & IFF_UP)) return;
    uint64_t flags = spinlock_acquire_irqsave(&lock6);
    uint64_t now = timer_get_ticks();
    if (iface->state==NEW) {
        iface->state=TENTATIVE;
        iface->deadline=now+SECOND;
        solicit(dev,iface->addr,true);
    } else if (iface->state==TENTATIVE && now>=iface->deadline) {
        iface->state=READY;
        klog(LOG_INFO,"IPv6: link-local ready on scope %u",iface->scope);
    }
    router_poll(dev,now);
    advertise_poll(dev,now);
    if (iface->state==READY && iface->address_state==IP6_TENTATIVE) {
        if (!iface->address_deadline) {
            iface->address_deadline=now+SECOND;
            solicit(dev,iface->address,true);
        } else if (now>=iface->address_deadline) {
            iface->address_state=IP6_READY;
            klog(LOG_INFO,"IPv6: configured address ready on scope %u",iface->scope);
        }
    }
    for (unsigned i=0; i<NEIGHBORS; ++i) {
        neighbor_t *e = &iface->neighbors[i];
        if (!e->deadline || now<e->deadline) continue;
        if (!e->size || e->probes>=3) {
            if (e->size) dev->tx_dropped++;
            e->deadline=0;
        } else {
            e->deadline=now+SECOND;
            e->probes++;
            solicit(dev,e->ip,false);
        }
    }
    spinlock_release_irqrestore(&lock6,flags);
}

/* A route change can invalidate a queued next hop. Resolved MAC mappings
   still belong to the same link and remain usable until their expiry. */
static void discard_pending(net_dev_t *dev, bool transit_only) {
    for (unsigned i=0; i<NEIGHBORS; ++i) {
        neighbor_t *e=&dev->ip6->neighbors[i];
        if (!e->size || !e->deadline || (transit_only && !e->transit)) continue;
        e->deadline=0;
        e->size=0;
        dev->tx_dropped++;
    }
}

static int configure_route(net_dev_t *dev, int request, struct ip6_config *cfg) {
    struct ipv6_if *f=dev->ip6;
    if (request==IP6_GET_ROUTE) {
        if (cfg->slot>=IP6_ROUTE_SLOTS) return -EINVAL;
        const route_t *r=&f->routes[cfg->slot];
        cfg->prefix_len=r->bits;
        memcpy(cfg->address,r->prefix,16);
        memcpy(cfg->gateway,r->gateway,16);
        return 0;
    }
    if (!cfg->prefix_len || cfg->prefix_len>128 || !routable(cfg->address)) return -EINVAL;
    /* Require a network address. Silently rounding an entered host can
       install a much wider route than the administrator intended. */
    unsigned bits=cfg->prefix_len, bytes=bits/8;
    if ((bits%8 && (cfg->address[bytes] & (0xff >> (bits%8)))) ||
        memcmp(cfg->address+(bits+7)/8,unspecified,16-(bits+7)/8)) return -EINVAL;
    if (request==IP6_SET_ROUTE &&
        (!link_local(cfg->gateway) || same(cfg->gateway,f->addr))) return -EINVAL;
    route_t *slot=NULL;
    for (unsigned i=0; i<IP6_ROUTE_SLOTS; ++i) {
        route_t *r=&f->routes[i];
        if (r->bits==bits && same(r->prefix,cfg->address)) { slot=r; break; }
        if (!r->bits && !slot) slot=r;
    }
    if (request==IP6_DEL_ROUTE) {
        if (!slot || !slot->bits) return -ENOENT;
        memset(slot,0,sizeof(*slot));
    } else {
        if (!slot) return -ENOBUFS;
        slot->bits=bits;
        memcpy(slot->prefix,cfg->address,16);
        memcpy(slot->gateway,cfg->gateway,16);
    }
    discard_pending(dev,false);
    return 0;
}

int ipv6_auto_config(int request, struct ip6_auto_info *info) {
    uint64_t flags=spinlock_acquire_irqsave(&lock6);
    int rc=-ENODEV;
    for (net_dev_t *d=network_devices; d; d=d->next) {
        struct ipv6_if *f=d->ip6;
        if (!f || f->scope!=info->scope) continue;
        rc=0;
        if (request==IP6_SET_AUTO) {
            if (info->enabled>1) { rc=-EINVAL; break; }
            f->auto_disabled=!info->enabled;
            reset_discovery(f);
        } else {
            uint64_t now=timer_get_ticks();
            const struct ra_router *r=ipv6_ra_gateway(&f->learned,now);
            info->enabled=!f->auto_disabled && !forwarding;
            info->slaac=f->automatic;
            info->preferred_seconds=f->automatic ? ipv6_lifetime(f->learned.preferred,now) : 0;
            info->valid_seconds=f->automatic ? ipv6_lifetime(f->learned.valid,now) : 0;
            info->deprecated=f->automatic && !info->preferred_seconds;
            info->router_seconds=r ? ipv6_lifetime(r->until,now) : 0;
            memcpy(info->router,r ? r->ip : unspecified,16);
            info->reserved=0;
        }
        break;
    }
    spinlock_release_irqrestore(&lock6,flags);
    return rc;
}

int ipv6_config(int request, struct ip6_config *cfg) {
    uint64_t flags=spinlock_acquire_irqsave(&lock6);
    int rc=-ENODEV;
    if (request==IP6_SET_FORWARD) {
        if (cfg->forwarding>1) { rc=-EINVAL; goto done; }
        if (forwarding!=(bool)cfg->forwarding) {
            for (net_dev_t *d=network_devices; d; d=d->next) {
                if (!d->ip6) continue;
                if (!cfg->forwarding) stop_advertising(d->ip6,timer_get_ticks());
                reset_discovery(d->ip6);
            }
        }
        forwarding=cfg->forwarding;
        if (!forwarding) {
            for (net_dev_t *d=network_devices; d; d=d->next) {
                if (d->ip6) discard_pending(d,true);
            }
        }
        rc=0;
        goto done;
    }
    for (net_dev_t *d=network_devices; d; d=d->next) {
        struct ipv6_if *iface=d->ip6;
        if (!iface || iface->scope!=cfg->scope) continue;
        rc=0;
        if (request==IP6_GET_CONFIG) {
            memcpy(cfg->address,iface->address,16);
            memcpy(cfg->gateway,default_gateway(iface,timer_get_ticks()),16);
            memcpy(cfg->link_local,iface->addr,16);
            cfg->prefix_len=iface->prefix_len;
            cfg->address_state=iface->address_state;
            cfg->link_state=iface->state;
            cfg->forwarding=forwarding;
        } else if (request==IP6_SET_ADDR) {
            bool clear=same(cfg->address,unspecified) && !cfg->prefix_len;
            if (!clear && (!routable(cfg->address) || !cfg->prefix_len || cfg->prefix_len>128)) {
                rc=-EINVAL; break;
            }
            stop_advertising(iface,timer_get_ticks());
            memcpy(iface->address,cfg->address,16);
            iface->prefix_len=cfg->prefix_len;
            iface->automatic=false;
            iface->address_state=clear ? IP6_NONE : IP6_TENTATIVE;
            iface->address_deadline=0;
            memset(iface->neighbors,0,sizeof(iface->neighbors));
        } else if (request==IP6_SET_VIA) {
            if (!same(cfg->gateway,unspecified) &&
                (!link_local(cfg->gateway) || same(cfg->gateway,iface->addr))) {
                rc=-EINVAL; break;
            }
            memcpy(iface->gateway,cfg->gateway,16);
            discard_pending(d,false);
        } else if (request==IP6_START_ADVERT) {
            rc=start_advertising(d,timer_get_ticks());
        } else if (request==IP6_STOP_ADVERT) {
            stop_advertising(iface,timer_get_ticks());
        } else if (request==IP6_GET_ADVERT) {
            memcpy(cfg->address,iface->advert.prefix,16);
            cfg->prefix_len=iface->advert.active ? 64 : 0;
            cfg->slot=iface->advert.withdrawals;
        } else if (request==IP6_GET_ROUTE || request==IP6_SET_ROUTE || request==IP6_DEL_ROUTE) {
            rc=configure_route(d,request,cfg);
        } else rc=-EINVAL;
        break;
    }
done:
    spinlock_release_irqrestore(&lock6,flags);
    return rc;
}

/* Pick the longest matching route. An equal score across interfaces requires
   an explicit scope or bound source address to choose an interface. */
static net_dev_t *select_route(uint32_t scope, const uint8_t *from, const uint8_t *to) {
    net_dev_t *best=NULL;
    int score=-1;
    for (net_dev_t *d=network_devices; d; d=d->next) {
        struct ipv6_if *f=d->ip6;
        if (!f || f->state!=READY || !(d->flags&IFF_UP) || (scope && f->scope!=scope)) continue;
        if (!same(from,unspecified) && !local_addr(f,from)) continue;
        if (link_local(from) && !link_local(to)) continue;
        const uint8_t *hop;
        int n=lookup(f,to,&hop);
        if (n<0) continue;
        if (n>score) { score=n; best=d; }
        else if (n==score) best=NULL;
    }
    return best;
}

int ipv6_bind_addr(sockaddr_in6_t *addr) {
    const uint8_t *ip=addr->sin6_addr.s6_addr;
    addr->sin6_flowinfo=0;
    if (same(ip,unspecified) || same(ip,loop)) return addr->sin6_scope_id ? -EADDRNOTAVAIL : 0;
    uint64_t flags=spinlock_acquire_irqsave(&lock6);
    net_dev_t *dev=select_route(addr->sin6_scope_id,ip,ip);
    if (dev) addr->sin6_scope_id=link_local(ip) ? dev->ip6->scope : 0;
    spinlock_release_irqrestore(&lock6,flags);
    return dev ? 0 : -EADDRNOTAVAIL;
}

int ipv6_route(sockaddr_in6_t *src, sockaddr_in6_t *dst, net_dev_t **out) {
    uint8_t *from=src->sin6_addr.s6_addr, *to=dst->sin6_addr.s6_addr;
    *out=NULL;
    dst->sin6_flowinfo=0;
    if (same(to,loop)) {
        if (dst->sin6_scope_id || (!same(from,unspecified) && !same(from,loop)))
            return -ENETUNREACH;
        memcpy(from,loop,16);
        return 0;
    }
    uint64_t flags=spinlock_acquire_irqsave(&lock6);
    uint32_t scope=dst->sin6_scope_id ? dst->sin6_scope_id : src->sin6_scope_id;
    net_dev_t *d=select_route(scope,from,to);
    if (d && src->sin6_scope_id && d->ip6->scope!=src->sin6_scope_id) d=NULL;
    if (d) {
        if (same(from,unspecified)) memcpy(from,link_local(to) ? d->ip6->addr : d->ip6->address,16);
        src->sin6_scope_id=link_local(from) ? d->ip6->scope : 0;
        dst->sin6_scope_id=link_local(to) ? d->ip6->scope : 0;
        if (!local_addr(d->ip6,to)) *out=d;
    }
    spinlock_release_irqrestore(&lock6,flags);
    return d ? 0 : -ENETUNREACH;
}

/* Caller holds lock6. An unresolved gateway queues the original IP destination
   and header, independently of the link-layer address being resolved. */
static int deliver(net_dev_t *dev, const uint8_t *packet, size_t n, bool transit) {
    const uint8_t *dst=packet+24;
    const uint8_t *hop;
    if (lookup(dev->ip6,dst,&hop)<0) return -ENETUNREACH;
    if (n>IP6_MTU || (dev->mtu && n>dev->mtu)) return -EMSGSIZE;
    uint64_t now=timer_get_ticks();
    neighbor_t *entry=NULL;
    for (unsigned i=0; i<NEIGHBORS; ++i) {
        neighbor_t *e=&dev->ip6->neighbors[i];
        if (!e->deadline || (!e->size && now>=e->deadline)) {
            if (!entry) entry=e;
        } else if (same(e->ip,hop)) {
            if (e->size) return -EAGAIN;
            emit(dev,e->mac,packet,n);
            return 0;
        }
    }
    if (!entry) return -ENOBUFS;
    memcpy(entry->ip,hop,16);
    memcpy(entry->packet,packet,n);
    entry->size=n;
    entry->transit=transit;
    entry->deadline=now+SECOND;
    entry->probes=1;
    solicit(dev,hop,false);
    return 0;
}

int ipv6_udp_send(net_dev_t *dev, const sockaddr_in6_t *src, const sockaddr_in6_t *dst,
                  const void *data, size_t len) {
    if (len>IP6_PAYLOAD-8) return -EMSGSIZE;
    const uint8_t *from=src->sin6_addr.s6_addr, *to=dst->sin6_addr.s6_addr;
    uint8_t packet[IP6_MTU], *udp=packet+40;
    header(packet,from,to,IPPROTO_UDP,len+8,64);
    memcpy(udp,&src->sin6_port,2);
    memcpy(udp+2,&dst->sin6_port,2);
    put16(udp+4,len+8);
    put16(udp+6,0);
    memcpy(udp+8,data,len);
    uint16_t sum=checksum(from,to,IPPROTO_UDP,udp,len+8);
    put16(udp+6,sum ? sum : 0xffff);
    uint64_t flags=spinlock_acquire_irqsave(&lock6);
    int rc=local_addr(dev->ip6,from) ? deliver(dev,packet,48+len,false) : -EADDRNOTAVAIL;
    spinlock_release_irqrestore(&lock6,flags);
    return rc ? rc : (int)len;
}

// Validate all options before changing address state or following a MAC.
static bool nd_options(const uint8_t *p, size_t n, uint8_t type,
                       const uint8_t *mac, bool *found) {
    *found=false;
    while (n) {
        if (n<2 || !p[1] || p[1]*8u>n) return false;
        size_t size=p[1]*8u;
        if (p[0]==type) {
            if (*found || size!=8 || memcmp(p+2,mac,6)) return false;
            *found=true;
        }
        p+=size;
        n-=size;
    }
    return true;
}

static void nd_receive(net_dev_t *dev, const uint8_t *mac, const uint8_t *src,
                       const uint8_t *dst, const uint8_t *body, size_t n) {
    struct ipv6_if *iface=dev->ip6;
    if (n<24 || body[1]) return;
    const uint8_t *target=body+8;
    bool ns=body[0]==NS, dad=same(src,unspecified), option;
    if ((!link_local(target) && !routable(target)) ||
        (!link_local(src) && !routable(src) && !(ns && dad))) return;
    if (!nd_options(body+24,n-24,ns ? 1 : 2,mac,&option)) return;
    bool link_target=same(target,iface->addr);
    bool global_target=iface->address_state!=IP6_NONE && same(target,iface->address);
    if (ns) {
        if (!link_target && !global_target) return;
        uint8_t group[16];
        solicited_node(target,group);
        if (dad && (option || !same(dst,group))) return;
        if (!dad && !same(dst,group) && !same(dst,target)) return;
    } else {
        if (!local_addr(iface,dst) && !same(dst,all_nodes)) return;
        if (dst[0]==0xff && (body[4]&0x40)) return;
    }
    if (!ns || dad) {
        if (link_target && iface->state==TENTATIVE) {
            iface->state=DUPLICATE;
            klog(LOG_WARN,"IPv6: duplicate link-local address on scope %u",iface->scope);
            return;
        }
        if (global_target && iface->address_state==IP6_TENTATIVE) {
            iface->address_state=IP6_DUPLICATE;
            klog(LOG_WARN,"IPv6: duplicate configured address on scope %u",iface->scope);
            return;
        }
    }
    if (iface->state!=READY) return;
    if (ns) {
        if (global_target && iface->address_state!=IP6_READY) return;
        uint8_t reply[32]={NA,[24]=2,1};
        reply[4]=(dad ? 0x20 : 0x60) | (forwarding ? 0x80 : 0);
        memcpy(reply+8,target,16);
        memcpy(reply+26,dev->mac_addr,6);
        transmit_icmp(dev,target,dad ? all_nodes : src,mac,reply,sizeof(reply));
        return;
    }
    // Accept only solicited responses to an outstanding multicast query.
    if (!(body[4]&0x40) || !option || !same(target,src)) return;
    for (unsigned i=0; i<NEIGHBORS; ++i) {
        neighbor_t *e=&iface->neighbors[i];
        if (!e->deadline || !e->size || !same(target,e->ip)) continue;
        memcpy(e->mac,mac,6);
        e->deadline=timer_get_ticks()+30*SECOND;
        /* Route lifetimes can expire during NDP. Re-evaluate the pending
           packet before sending it to the originally selected next hop. */
        const uint8_t *hop;
        const uint8_t *from=e->transit ? unspecified : e->packet+8;
        if (select_route(link_local(e->packet+24) ? iface->scope : 0,from,e->packet+24)==dev &&
            lookup(iface,e->packet+24,&hop)>=0 && same(hop,e->ip))
            emit(dev,e->mac,e->packet,e->size);
        else dev->tx_dropped++;
        e->size=0;
        return;
    }
}

/* Errors quote the original datagram and fit the minimum IPv6 MTU. */
static void route_error(const uint8_t *ip, size_t n, unsigned type, unsigned mtu) {
    static uint64_t next_error;
    uint64_t now=timer_get_ticks();
    if (now<next_error || (ip[6]==ICMP6 && (n<=40 || ip[40]<128))) return;
    net_dev_t *back=select_route(0,unspecified,ip+8);
    if (!back) return;
    uint8_t packet[1280], *body=packet+40;
    if (n>sizeof(packet)-48) n=sizeof(packet)-48;
    memset(body,0,8);
    body[0]=type;
    if (type==2) { put16(body+4,mtu>>16); put16(body+6,mtu); }
    memcpy(body+8,ip,n);
    header(packet,back->ip6->address,ip+8,ICMP6,8+n,64);
    put16(body+2,checksum(packet+8,packet+24,ICMP6,body,8+n));
    next_error=now+SECOND/10;
    deliver(back,packet,48+n,false);
}

static void forward_packet(net_dev_t *in, const uint8_t *ip, size_t n) {
    if (!forwarding || !routable(ip+8) || !routable(ip+24)) return;
    /* This router has no Hop-by-Hop option processor. */
    if (!ip[6] || (ip[6]==ICMP6 && n>40 && ip[40]>=133 && ip[40]<=137)) return;
    if (ip[7]<=1) { route_error(ip,n,3,0); return; }
    net_dev_t *out=select_route(0,unspecified,ip+24);
    if (!out) { route_error(ip,n,1,0); return; }
    if (local_addr(out->ip6,ip+24)) return;
    size_t mtu=out->mtu && out->mtu<IP6_MTU ? out->mtu : IP6_MTU;
    if (n>mtu) { route_error(ip,n,2,mtu); return; }
    uint8_t packet[IP6_MTU];
    memcpy(packet,ip,n);
    packet[7]--;
    if (deliver(out,packet,n,true)) in->rx_dropped++;
}

void ipv6_receive(net_dev_t *dev, const uint8_t *frame, size_t size) {
    struct ipv6_if *iface=dev->ip6;
    if (!iface || size<54 || !(dev->flags & IFF_UP)) return;
    const uint8_t *mac=frame+6, *ip=frame+14, *src=ip+8, *dst=ip+24, *body=ip+40;
    size_t n=get16(ip+4);
    if ((ip[0]>>4)!=6 || !ip[7] || n>size-54 ||
        (mac[0]&1) || !memcmp(mac,dev->mac_addr,6) || !memcmp(mac,unspecified,6))
        return;
    if (dst[0]==0xff) {
        if (frame[0]!=0x33 || frame[1]!=0x33 || memcmp(frame+2,dst+12,4)) return;
    } else if (memcmp(frame,dev->mac_addr,6)) return;

    uint64_t flags=spinlock_acquire_irqsave(&lock6);
    if (dst[0]!=0xff && !local_addr(iface,dst)) {
        if (iface->state==READY) forward_packet(dev,ip,n+40);
        goto done;
    }
    if (n<8 || n>IP6_PAYLOAD || (ip[6]!=ICMP6 && ip[6]!=IPPROTO_UDP)) goto done;
    if (checksum(src,dst,ip[6],body,n)) { dev->rx_errors++; goto done; }
    if (ip[6]==ICMP6 && body[0]==RS) {
        bool source_option;
        if (ip[7]!=255 || body[1] || !iface->advert.active ||
            (!same(dst,all_routers) && !local_addr(iface,dst)) ||
            (!same(src,unspecified) && !link_local(src) && !routable(src)) ||
            !nd_options(body+8,n-8,1,mac,&source_option) ||
            (same(src,unspecified) && source_option)) goto done;
        uint64_t next=multicast_time(&iface->advert,timer_get_ticks()+jitter(&iface->advert,SECOND/2+1));
        if (next<iface->advert.next) iface->advert.next=next;
        goto done;
    }
    if (ip[6]==ICMP6 && body[0]==RA) {
        bool source_option;
        if (ip[7]!=255 || body[1] || n<16 || !link_local(src) || same(src,iface->addr) ||
            (!same(dst,all_nodes) && !local_addr(iface,dst)) ||
            iface->state!=READY || forwarding || iface->auto_disabled ||
            !nd_options(body+16,n-16,1,mac,&source_option)) goto done;
        uint64_t now=timer_get_ticks();
        ipv6_ra_update(&iface->learned,src,iface->addr+8,body,n,now);
        sync_slaac(iface,now);
        goto done;
    }
    if (ip[6]==ICMP6 && (body[0]==NS || body[0]==NA)) {
        if (ip[7]==255) nd_receive(dev,mac,src,dst,body,n);
        goto done;
    }
    if (iface->state!=READY || !local_addr(iface,dst) || same(src,dst) ||
        (!link_local(src) && !routable(src))) goto done;
    if (ip[6]==ICMP6 && body[0]==128 && !body[1]) {
        uint8_t reply[IP6_MTU];
        header(reply,dst,src,ICMP6,n,64);
        memcpy(reply+40,body,n);
        reply[40]=129;
        put16(reply+42,0);
        put16(reply+42,checksum(dst,src,ICMP6,reply+40,n));
        if (link_local(src)) emit(dev,mac,reply,n+40);
        else {
            net_dev_t *out=select_route(0,dst,src);
            if (out) deliver(out,reply,n+40,false);
        }
    } else if (ip[6]==IPPROTO_UDP && get16(body+4)==n && get16(body+6) && get16(body+2)) {
        sockaddr_in6_t from={.sin6_family=AF_INET6}, to=from;
        from.sin6_scope_id=link_local(src) ? iface->scope : 0;
        to.sin6_scope_id=link_local(dst) ? iface->scope : 0;
        memcpy(&from.sin6_addr,src,16);
        memcpy(&to.sin6_addr,dst,16);
        memcpy(&from.sin6_port,body,2);
        memcpy(&to.sin6_port,body+2,2);
        spinlock_release_irqrestore(&lock6,flags);
        sock_udp6_receive(&from,&to,body+8,n-8);
        return;
    }
done:
    spinlock_release_irqrestore(&lock6,flags);
}
