#include "dns.h"
#include "udp.h"
#include "net.h"
#include "heap.h"
#include "kstring.h"
#include "log.h"
#include "thread.h"
#include "scheduler.h"
#include "random.h"
#include "spinlock.h"

#define DNS_PORT       53
#define DNS_LOCAL_PORT 5300
#define DNS_TIMEOUT    5000000

typedef struct {
    uint16_t id;
    uint16_t flags;
    uint16_t qdcount;
    uint16_t ancount;
    uint16_t nscount;
    uint16_t arcount;
} __attribute__((packed)) dns_header_t;

#define DNS_MAX_NAME 255
#define DNS_MAX_MESSAGE 512 // Plain UDP query without EDNS.
#define DNS_SLOTS 8

typedef struct {
    uint32_t server, local, result;
    uint16_t id;
    size_t name_len;
    uint8_t name[DNS_MAX_NAME];
} dns_query_t;

static uint32_t dns_server_ip;
static dns_query_t pending[DNS_SLOTS];
static spinlock_t dns_lock;

static uint8_t dns_lower(uint8_t c) {
    return c >= 'A' && c <= 'Z' ? c + ('a' - 'A') : c;
}

static uint16_t dns_u16(const uint8_t *p) {
    return (uint16_t)p[0] << 8 | p[1];
}

static int dns_encode_name(const char *hostname, uint8_t *out, size_t out_cap, size_t *out_len) {
    size_t pos = 0;
    const char *p = hostname;
    while (*p) {
        const char *dot = p;
        while (*dot && *dot != '.') dot++;
        size_t label_len = (size_t)(dot - p);
        if (label_len == 0 || label_len > 63) return -1;
        if (pos + 1 + label_len + 1 > out_cap) return -1;
        out[pos++] = (uint8_t)label_len;
        for (size_t i = 0; i < label_len; i++) out[pos++] = dns_lower((uint8_t)p[i]);
        p = dot;
        if (*p == '.') p++;
    }
    if (pos + 1 > out_cap) return -1;
    out[pos++] = 0; /* root label */
    *out_len = pos;
    return 0;
}

// Expand a wire name to lower-case label bytes, not a dot-joined string.
// Compression targets must precede the previous target. This bounds cycles
// even when a pointer follows several literal labels.
static int dns_name(const uint8_t *msg, size_t len, size_t *cursor, uint8_t *out) {
    size_t pos = *cursor, limit = pos, written = 0;
    unsigned jumps = 0;
    while (pos < len) {
        uint8_t n = msg[pos++];
        if ((n & 0xc0) == 0xc0) {
            if (pos == len || ++jumps > 32) return 0;
            size_t target = ((size_t)(n & 63) << 8) | msg[pos++];
            if (target < sizeof(dns_header_t) || target >= limit) return 0;
            if (jumps == 1) *cursor = pos;
            pos = limit = target;
            continue;
        }
        if (n > 63 || n > len-pos || written + 1 + n > DNS_MAX_NAME) return 0;
        out[written++] = n;
        if (!n) {
            if (!jumps) *cursor = pos;
            return (int)written;
        }
        for (unsigned i = 0; i < n; i++) out[written++] = dns_lower(msg[pos++]);
    }
    return 0;
}

// Only an IN A record owned by the question or an explicitly linked CNAME
// may satisfy a request. Never promote glue from the additional section.
static uint32_t dns_answer(const dns_query_t *q, const uint8_t *msg, size_t len) {
    if (len < sizeof(dns_header_t) || len > DNS_MAX_MESSAGE) return 0;
    uint16_t flags = dns_u16(msg+2);
    // QR=1, standard query, no truncation, reserved Z bit clear, NOERROR.
    if ((flags & 0xfa4f) != 0x8000 || dns_u16(msg+4) != 1) return 0;
    unsigned answers = dns_u16(msg+6);
    unsigned records = answers + dns_u16(msg+8) + dns_u16(msg+10);
    if (!answers || records > len/11) return 0;
    size_t pos = sizeof(dns_header_t);
    uint8_t expected[DNS_MAX_NAME], name[DNS_MAX_NAME];
    size_t wanted = dns_name(msg,len,&pos,expected);
    if (!wanted || wanted != q->name_len || memcmp(expected,q->name,wanted) ||
        len-pos < 4 || dns_u16(msg+pos) != 1 || dns_u16(msg+pos+2) != 1) return 0;
    pos += 4;

    struct { uint16_t owner, type, data; } rr[DNS_MAX_MESSAGE/11];
    for (unsigned i = 0; i < records; i++) {
        unsigned owner = pos;
        if (!dns_name(msg,len,&pos,name) || len-pos < 10) return 0;
        uint16_t type = dns_u16(msg+pos), cls = dns_u16(msg+pos+2);
        unsigned size = dns_u16(msg+pos+8);
        pos += 10;
        if (size > len-pos) return 0;
        if (i < answers) {
            if (cls != 1 || (type == 1 && size != 4)) return 0;
            if (type == 5) {
                size_t target = pos;
                if (!dns_name(msg,len,&target,name) || target != pos+size) return 0;
            }
            rr[i].owner = owner;
            rr[i].type = type;
            rr[i].data = pos;
        }
        pos += size;
    }
    if (pos != len) return 0;

    // Answers need not arrive in dependency order. A chain cannot legitimately
    // use more aliases than there are answer records.
    for (unsigned hop = 0; hop < answers && hop < 16; hop++) {
        size_t alias = 0, address = 0;
        for (unsigned i = 0; i < answers; i++) {
            size_t owner = rr[i].owner;
            if ((size_t)dns_name(msg,len,&owner,name) != wanted ||
                memcmp(name,expected,wanted)) continue;
            if (rr[i].type == 5) {
                if (alias) return 0;
                alias = rr[i].data;
            } else if (rr[i].type == 1 && !address) address = rr[i].data;
        }
        if (address) {
            if (alias) return 0;
            return (uint32_t)dns_u16(msg+address) << 16 | dns_u16(msg+address+2);
        }
        if (!alias || !(wanted = dns_name(msg,len,&alias,expected))) return 0;
    }
    return 0;
}

static void dns_reply_handler(net_dev_t *dev, const ipv4_header_t *ip,
                              udp_header_t *udp, const uint8_t *data, size_t len) {
    (void)dev;
    if (!data || !ip || !udp || len < sizeof(dns_header_t) || len > DNS_MAX_MESSAGE ||
        __builtin_bswap16(udp->src_port) != DNS_PORT ||
        __builtin_bswap16(udp->dest_port) != DNS_LOCAL_PORT ||
        __builtin_bswap16(udp->length) != sizeof(*udp)+len) return;
    uint64_t irq = spinlock_acquire_irqsave(&dns_lock);
    for (unsigned i = 0; i < DNS_SLOTS; i++) {
        dns_query_t *q = &pending[i];
        if (!q->server || q->server != __builtin_bswap32(ip->src_ip) ||
            q->local != __builtin_bswap32(ip->dest_ip) || q->id != dns_u16(data) ||
            q->result) continue;
        uint32_t ip4 = dns_answer(q,data,len);
        if (ip4) __atomic_store_n(&q->result,ip4,__ATOMIC_RELEASE);
        break;
    }
    spinlock_release_irqrestore(&dns_lock,irq);
}

static dns_query_t *start_query(uint32_t server, uint16_t id, const uint8_t *name, size_t size) {
    uint64_t irq = spinlock_acquire_irqsave(&dns_lock);
    dns_query_t *q = NULL;
    for (unsigned i = 0; i < DNS_SLOTS; i++) {
        if (pending[i].server == server && pending[i].id == id) { q = NULL; break; }
        if (!pending[i].server) q = &pending[i];
    }
    if (q) {
        q->server = server;
        q->local = (server >> 24) == 127 ? 0x7f000001 : ip_get_local_ip();
        q->id = id;
        q->result = 0;
        q->name_len = size;
        memcpy(q->name,name,size);
    }
    spinlock_release_irqrestore(&dns_lock,irq);
    return q;
}

void dns_init(uint32_t nameserver_ip) {
    static int registered;
    dns_server_ip = nameserver_ip;
    if (!registered) {
        udp_register_handler(DNS_LOCAL_PORT, dns_reply_handler);
        registered = 1;
    }
    klog(LOG_INFO, "DNS: Initialized.");
}

uint32_t dns_resolve(const char *hostname) {
    if (!hostname || !*hostname) return 0;

    uint32_t servers[3];
    int server_count = 0;
    if (dns_server_ip != 0) {
        servers[server_count++] = dns_server_ip;
    }
    // Google Public DNS (8.8.8.8)
    uint32_t google_dns = (8 << 24) | (8 << 16) | (8 << 8) | 8;
    if (dns_server_ip != google_dns) {
        servers[server_count++] = google_dns;
    }
    // Cloudflare Public DNS (1.1.1.1)
    uint32_t cf_dns = (1 << 24) | (1 << 16) | (1 << 8) | 1;
    if (dns_server_ip != cf_dns) {
        servers[server_count++] = cf_dns;
    }

    for (int s = 0; s < server_count; s++) {
        uint32_t current_server = servers[s];

        /* Build DNS query */
        uint8_t  buf[512];
        memset(buf, 0, sizeof(buf));

        uint16_t id;
        if (random_get_bytes(&id,sizeof(id))) {
            klog(LOG_WARN, "DNS: no secure transaction ID");
            return 0;
        }

        dns_header_t *hdr = (dns_header_t *)buf;
        hdr->id      = __builtin_bswap16(id);
        hdr->flags   = __builtin_bswap16(0x0100); /* RD=1 */
        hdr->qdcount = __builtin_bswap16(1);

        size_t   name_len = 0;
        uint8_t *qptr     = buf + sizeof(dns_header_t);
        if (dns_encode_name(hostname, qptr, DNS_MAX_NAME, &name_len) != 0) {
            klog(LOG_WARN, "DNS: Hostname too long or invalid: %s", hostname);
            return 0;
        }
        dns_query_t *q = start_query(current_server,id,qptr,name_len);
        if (!q) continue;
        qptr += name_len;
        *qptr++ = 0; *qptr++ = 1; // QTYPE A
        *qptr++ = 0; *qptr++ = 1; // QCLASS IN

        size_t total = (size_t)(qptr - buf);
        udp_send_packet(current_server, DNS_LOCAL_PORT, DNS_PORT, buf, total);

        /* Wait for reply with a deadline */
        uint64_t deadline_ticks = timer_get_ticks() + (DNS_TIMEOUT / 20000);
        while (!__atomic_load_n(&q->result,__ATOMIC_ACQUIRE)) {
            if (timer_get_ticks() >= deadline_ticks) break;
            extern void net_poll(void);
            net_poll();
            schedule();
        }

        uint64_t irq = spinlock_acquire_irqsave(&dns_lock);
        uint32_t dns_result = q->result;
        q->server = 0; // Late or duplicate replies are no longer eligible.
        spinlock_release_irqrestore(&dns_lock,irq);
        if (dns_result) {
            klog(LOG_INFO, "DNS: Resolved %s -> %d.%d.%d.%d via server %d.%d.%d.%d", hostname,
                 (dns_result >> 24) & 0xFF, (dns_result >> 16) & 0xFF,
                 (dns_result >>  8) & 0xFF,  dns_result        & 0xFF,
                 (current_server >> 24) & 0xFF, (current_server >> 16) & 0xFF,
                 (current_server >>  8) & 0xFF,  current_server        & 0xFF);
            return dns_result;
        }
    }

    klog(LOG_WARN, "DNS: Resolve timeout for %s after trying all nameservers.", hostname);
    return 0;
}
