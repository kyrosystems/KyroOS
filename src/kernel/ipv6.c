// IPv6 on a single Ethernet link. No forwarding, fragments or extension headers.
#include "ipv6.h"
#include "errno.h"
#include "heap.h"
#include "isr.h"
#include "kstring.h"
#include "log.h"
#include "spinlock.h"

#define IP6_MTU 1500
#define IP6_PAYLOAD (IP6_MTU - 40)
#define ICMP6 58
#define NS 135
#define NA 136
#define SECOND 100u
#define NEIGHBORS 8

// Each incomplete entry owns one UDP datagram until resolution or timeout.
// Never retain userspace pointers across an asynchronous NDP exchange.
typedef struct {
    uint8_t ip[16], mac[6];
    uint64_t deadline;
    unsigned probes;
    uint16_t size;
    uint8_t udp[IP6_PAYLOAD];
} neighbor_t;

struct ipv6_if {
    uint32_t scope;
    uint8_t addr[16];
    enum { NEW, TENTATIVE, READY, DUPLICATE } state;
    uint64_t deadline;
    neighbor_t neighbors[NEIGHBORS];
};

static spinlock_t lock6;
static uint32_t next_scope = 1;
static const uint8_t unspecified[16], loop[16] = {[15]=1};
static const uint8_t all_nodes[16] = {0xff, 2, [15]=1};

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

static void transmit(net_dev_t *dev, const uint8_t *src, const uint8_t *dst,
                     const uint8_t *mac, uint8_t protocol, const uint8_t *body, size_t n) {
    uint8_t frame[14+IP6_MTU];
    uint8_t *ip = frame+14, *payload = ip+40;
    if (n>IP6_PAYLOAD || (dev->mtu && n+40>dev->mtu)) {
        dev->tx_dropped++;
        return;
    }
    if (dst[0]==0xff) {
        frame[0]=frame[1]=0x33;
        memcpy(frame+2,dst+12,4);
    } else memcpy(frame,mac,6);
    memcpy(frame+6,dev->mac_addr,6);
    put16(frame+12,0x86dd);
    memset(ip,0,4);
    ip[0]=0x60;
    put16(ip+4,n);
    ip[6]=protocol;
    ip[7]=protocol==ICMP6 && (body[0]==NS || body[0]==NA) ? 255 : 64;
    memcpy(ip+8,src,16);
    memcpy(ip+24,dst,16);
    memcpy(payload,body,n);
    size_t off = protocol==ICMP6 ? 2 : 6;
    put16(payload+off,0);
    uint16_t sum = checksum(src,dst,protocol,payload,n);
    put16(payload+off,!sum && protocol==IPPROTO_UDP ? 0xffff : sum);
    dev->send_packet(dev,frame,54+n);
}

static void solicit(net_dev_t *dev, const uint8_t *target, bool dad) {
    uint8_t group[16], body[32] = {NS, [24]=1, 1};
    solicited_node(target,group);
    memcpy(body+8,target,16);
    memcpy(body+26,dev->mac_addr,6);
    transmit(dev,dad ? unspecified : dev->ip6->addr,group,NULL,ICMP6,body,dad ? 24 : 32);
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

// A missing zone is unambiguous only if a single matching interface is ready.
static net_dev_t *interface(uint32_t scope, const uint8_t *local) {
    net_dev_t *match=NULL;
    for (net_dev_t *d=network_devices; d; d=d->next) {
        struct ipv6_if *iface = d->ip6;
        if (!iface || !(d->flags & IFF_UP) || iface->state!=READY) continue;
        if (scope && iface->scope!=scope) continue;
        if (!same(local,unspecified) && !same(local,iface->addr)) continue;
        if (match) return NULL;
        match=d;
    }
    return match;
}

int ipv6_bind_addr(sockaddr_in6_t *addr) {
    const uint8_t *ip=addr->sin6_addr.s6_addr;
    addr->sin6_flowinfo=0;
    if (same(ip,unspecified) || same(ip,loop)) return addr->sin6_scope_id ? -EADDRNOTAVAIL : 0;
    uint64_t flags = spinlock_acquire_irqsave(&lock6);
    net_dev_t *dev=interface(addr->sin6_scope_id,ip);
    if (dev) addr->sin6_scope_id=dev->ip6->scope;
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
    if (!link_local(to)) return -ENETUNREACH;
    uint64_t flags = spinlock_acquire_irqsave(&lock6);
    net_dev_t *dev=interface(dst->sin6_scope_id ? dst->sin6_scope_id : src->sin6_scope_id,from);
    if (dev && src->sin6_scope_id && src->sin6_scope_id!=dev->ip6->scope) dev=NULL;
    if (dev) {
        memcpy(from,dev->ip6->addr,16);
        src->sin6_scope_id=dst->sin6_scope_id=dev->ip6->scope;
        if (!same(from,to)) *out=dev;
    }
    spinlock_release_irqrestore(&lock6,flags);
    return dev ? 0 : -ENETUNREACH;
}

int ipv6_udp_send(net_dev_t *dev, const sockaddr_in6_t *src, const sockaddr_in6_t *dst,
                  const void *data, size_t len) {
    if (len>IP6_PAYLOAD-8 || (dev->mtu && len+48>dev->mtu)) return -EMSGSIZE;
    const uint8_t *to=dst->sin6_addr.s6_addr;
    uint64_t flags=spinlock_acquire_irqsave(&lock6);
    uint64_t now=timer_get_ticks();
    neighbor_t *entry=NULL;
    bool cached=false;
    int result=-ENOBUFS;
    for (unsigned i=0; i<NEIGHBORS; ++i) {
        neighbor_t *e=&dev->ip6->neighbors[i];
        if (!e->deadline || (!e->size && now>=e->deadline)) {
            if (!entry) entry=e;
        } else if (same(e->ip,to)) {
            if (e->size) { result=-EAGAIN; goto done; }
            cached=true;
            entry=e;
            break;
        }
    }
    if (!entry) goto done;
    uint8_t *udp=entry->udp;
    memcpy(udp,&src->sin6_port,2);
    memcpy(udp+2,&dst->sin6_port,2);
    put16(udp+4,len+8);
    put16(udp+6,0);
    memcpy(udp+8,data,len);
    if (cached) transmit(dev,dev->ip6->addr,to,entry->mac,IPPROTO_UDP,udp,len+8);
    else {
        memcpy(entry->ip,to,16);
        entry->size=len+8;
        entry->deadline=now+SECOND;
        entry->probes=1;
        solicit(dev,to,false);
    }
    result=(int)len;
done:
    spinlock_release_irqrestore(&lock6,flags);
    return result;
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
    if (!link_local(target) || (!link_local(src) && !(ns && dad))) return;
    if (!nd_options(body+24,n-24,ns ? 1 : 2,mac,&option)) return;
    if (ns) {
        if (!same(target,iface->addr)) return;
        uint8_t group[16];
        solicited_node(target,group);
        if (dad && (option || !same(dst,group))) return;
        if (!dad && !same(dst,group) && !same(dst,iface->addr)) return;
    } else {
        if (!same(dst,iface->addr) && !same(dst,all_nodes)) return;
        if (dst[0]==0xff && (body[4]&0x40)) return;
    }
    if (iface->state==TENTATIVE && same(target,iface->addr) && (!ns || dad)) {
        iface->state=DUPLICATE;
        klog(LOG_WARN,"IPv6: duplicate link-local address on scope %u",iface->scope);
        return;
    }
    if (iface->state!=READY) return;
    if (ns) {
        uint8_t reply[32]={NA,[24]=2,1};
        reply[4]=dad ? 0x20 : 0x60; // Override and, for unicast replies, Solicited.
        memcpy(reply+8,iface->addr,16);
        memcpy(reply+26,dev->mac_addr,6);
        transmit(dev,iface->addr,dad ? all_nodes : src,mac,ICMP6,reply,sizeof(reply));
        return;
    }
    // Accept only solicited responses to an outstanding multicast query.
    if (!(body[4]&0x40) || !option || !same(target,src)) return;
    for (unsigned i=0; i<NEIGHBORS; ++i) {
        neighbor_t *e=&iface->neighbors[i];
        if (!e->deadline || !e->size || !same(target,e->ip)) continue;
        memcpy(e->mac,mac,6);
        e->deadline=timer_get_ticks()+30*SECOND;
        transmit(dev,iface->addr,e->ip,e->mac,IPPROTO_UDP,e->udp,e->size);
        e->size=0;
        return;
    }
}

void ipv6_receive(net_dev_t *dev, const uint8_t *frame, size_t size) {
    struct ipv6_if *iface=dev->ip6;
    if (!iface || size<54 || !(dev->flags & IFF_UP)) return;
    const uint8_t *mac=frame+6, *ip=frame+14, *src=ip+8, *dst=ip+24, *body=ip+40;
    size_t n=get16(ip+4);
    if ((ip[0]>>4)!=6 || !ip[7] || n<8 || n>IP6_PAYLOAD || n>size-54 ||
        (mac[0]&1) || !memcmp(mac,dev->mac_addr,6) || !memcmp(mac,unspecified,6))
        return;
    if (dst[0]==0xff) {
        if (frame[0]!=0x33 || frame[1]!=0x33 || memcmp(frame+2,dst+12,4)) return;
    } else if (!same(dst,iface->addr) || memcmp(frame,dev->mac_addr,6)) return;
    if (ip[6]!=ICMP6 && ip[6]!=IPPROTO_UDP) return;
    if (checksum(src,dst,ip[6],body,n)) { dev->rx_errors++; return; }

    uint64_t flags=spinlock_acquire_irqsave(&lock6);
    if (ip[6]==ICMP6 && (body[0]==NS || body[0]==NA)) {
        if (ip[7]==255) nd_receive(dev,mac,src,dst,body,n);
        spinlock_release_irqrestore(&lock6,flags);
        return;
    }
    bool ready=iface->state==READY;
    spinlock_release_irqrestore(&lock6,flags);
    if (!ready || !link_local(src) || !same(dst,iface->addr) || same(src,dst)) return;
    if (ip[6]==ICMP6 && body[0]==128 && !body[1]) {
        uint8_t reply[IP6_PAYLOAD];
        memcpy(reply,body,n);
        reply[0]=129;
        transmit(dev,dst,src,mac,ICMP6,reply,n);
    } else if (ip[6]==IPPROTO_UDP && get16(body+4)==n && get16(body+6) && get16(body+2)) {
        sockaddr_in6_t from={.sin6_family=AF_INET6,.sin6_scope_id=iface->scope}, to=from;
        memcpy(&from.sin6_addr,src,16);
        memcpy(&to.sin6_addr,dst,16);
        memcpy(&from.sin6_port,body,2);
        memcpy(&to.sin6_port,body+2,2);
        sock_udp6_receive(&from,&to,body+8,n-8);
    }
}
