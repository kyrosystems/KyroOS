#include "socket.h"
#include "vfs.h"
#include "errno.h"
#include "heap.h"
#include "isr.h" // timer_get_ticks
#include "ip.h"
#include "kstring.h"
#include "log.h"
#include "net.h"
#include "ipv6.h"
#include "udp.h"
#include "tcp.h"
#include "thread.h"
#include "scheduler.h"
#include "spinlock.h"
#include "dhcp.h"

socket_t *active_sockets = NULL;
static spinlock_t sock_lock = {0};

static int sock_should_abort(void) {
    thread_t *cur = get_current_thread();
    if (!cur) return 0;
    if (cur->state == THREAD_DEAD) return 1;
    return (cur->sig_pending & ~cur->sig_mask) != 0;
}

// Keep source and payload boundaries even for empty or truncated datagrams.
static bool enqueue_locked(socket_t *s, const uint8_t *data, size_t len,
                           uint32_t ip, uint16_t port) {
    unsigned i = s->proto_data.udp_data.count;
    size_t used = s->proto_data.udp_data.recv_data_len;
    if (i == 16 || len > s->proto_data.udp_data.recv_buffer_size - used) {
        s->rx_dropped_ctr++;
        return false;
    }
    s->proto_data.udp_data.packets[i].ip = ip;
    s->proto_data.udp_data.packets[i].port = port;
    s->proto_data.udp_data.packets[i].size = len;
    memcpy(s->proto_data.udp_data.recv_buffer + used, data, len);
    s->proto_data.udp_data.recv_data_len += len;
    s->proto_data.udp_data.count++;
    return true;
}

static size_t sock_dgram_consume_locked(socket_t *s, void *buf, size_t len) {
    size_t size = s->proto_data.udp_data.packets[0].size;
    s->recv_src_ip = s->proto_data.udp_data.packets[0].ip;
    s->recv_src_port = s->proto_data.udp_data.packets[0].port;
    if (len > size) len = size;
    uint8_t *data = s->proto_data.udp_data.recv_buffer;
    memcpy(buf, data, len);
    s->proto_data.udp_data.recv_data_len -= size;
    memmove(data, data + size, s->proto_data.udp_data.recv_data_len);
    unsigned n = --s->proto_data.udp_data.count;
    memmove(s->proto_data.udp_data.packets, s->proto_data.udp_data.packets + 1,
            n * sizeof(s->proto_data.udp_data.packets[0]));
    return len;
}

/* Full network service tick from blocking receive paths: drain NIC RX
 * rings and drive ARP/DHCP retransmissions, so a ping (or any datagram
 * wait) makes progress even when every other thread is blocked. */
static void sockets_poll_nics(void) {
    extern void net_poll(void);
    net_poll();
}

/* ── UDP receive handler (called from UDP layer) ─────────────────────────── */
void sock_udp_receive_packet_handler(net_dev_t *net_dev, const ipv4_header_t *ip_hdr,
                                     udp_header_t *udp_hdr, const uint8_t *data, size_t len) {
    (void)net_dev;

    uint16_t dst_port = __builtin_bswap16(udp_hdr->dest_port);

    /* DHCP client port — hand off directly */
    if (dst_port == 68 || dst_port == 67) {
        dhcp_handle_packet((dhcp_packet_t *)data, len);
        return;
    }

    /* Hand off to kernel UDP protocol handlers (e.g. DNS client on port 5300) */
    udp_handle_packet(net_dev, ip_hdr, (const uint8_t *)udp_hdr, len + sizeof(udp_header_t));

    uint64_t iflags = spinlock_acquire_irqsave(&sock_lock);
    socket_t *sock = active_sockets;
    while (sock) {
        if (sock->domain == AF_INET && sock->protocol == IPPROTO_UDP &&
            sock->local_addr.sin_port == udp_hdr->dest_port) {
            uint32_t ip = __builtin_bswap32(ip_hdr->src_ip);
            if (sock->state == SOCK_STATE_CONNECTED &&
                (sock->remote_addr.sin_addr != ip || sock->remote_addr.sin_port != udp_hdr->src_port)) {
                spinlock_release_irqrestore(&sock_lock, iflags);
                return;
            }
            if (enqueue_locked(sock, data, len, ip, __builtin_bswap16(udp_hdr->src_port)))
                waitqueue_wakeup_all(&sock->waiting_threads);
            spinlock_release_irqrestore(&sock_lock, iflags);
            return;
        }
        sock = sock->next;
    }
    spinlock_release_irqrestore(&sock_lock, iflags);
}

/* ── RAW (ICMP) delivery: route echo replies to raw ICMP sockets ─────────── */
void sock_raw_icmp_receive(net_dev_t *net_dev, const ipv4_header_t *ip_hdr,
                           const uint8_t *data, size_t len) {
    (void)net_dev;
    uint64_t iflags = spinlock_acquire_irqsave(&sock_lock);
    socket_t *sock = active_sockets;
    while (sock) {
        if (sock->type == SOCK_RAW && sock->protocol == IPPROTO_ICMP) {
            if (enqueue_locked(sock, data, len, __builtin_bswap32(ip_hdr->src_ip), 0))
                waitqueue_wakeup_all(&sock->waiting_threads);
        }
        sock = sock->next;
    }
    spinlock_release_irqrestore(&sock_lock, iflags);
}

/* ── Dispatcher called from IP layer ─────────────────────────────────────── */
void sock_handle_incoming_packet(net_dev_t *net_dev, const ipv4_header_t *ip_hdr,
                                 const uint8_t *payload, size_t payload_size,
                                 uint8_t protocol) {
    switch (protocol) {
        case IPPROTO_UDP: {
            if (payload_size < sizeof(udp_header_t)) return;
            udp_header_t  *udp_hdr  = (udp_header_t *)payload;
            const uint8_t *udp_data = payload + sizeof(udp_header_t);
            size_t wire_size = __builtin_bswap16(udp_hdr->length);
            if (wire_size < sizeof(*udp_hdr) || wire_size > payload_size) return;
            size_t udp_len = wire_size - sizeof(*udp_hdr);
            sock_udp_receive_packet_handler(net_dev, ip_hdr, udp_hdr, udp_data, udp_len);
            break;
        }
        case IPPROTO_TCP:
            tcp_handle_packet(net_dev, ip_hdr, payload, payload_size);
            break;
        default:
            klog(LOG_WARN, "SOCKET: Unknown protocol %d.", protocol);
            break;
    }
}

/* ── sock_create ─────────────────────────────────────────────────────────── */
socket_t *sock_create(int domain, int type, int protocol) {
    if (domain != AF_INET && !(domain == AF_INET6 && type == SOCK_DGRAM)) {
        klog(LOG_ERROR, "SOCKET: Unsupported domain %d", domain);
        return NULL;
    }
    int is_udp = (type == SOCK_DGRAM && (protocol == IPPROTO_UDP || protocol == 0));
    int is_tcp = (type == SOCK_STREAM && (protocol == IPPROTO_TCP || protocol == 0));
    int is_raw = (type == SOCK_RAW && protocol == IPPROTO_ICMP);
    if (!is_udp && !is_tcp && !is_raw) {
        klog(LOG_ERROR, "SOCKET: Unsupported type/protocol %d/%d", type, protocol);
        return NULL;
    }

    socket_t *sock = (socket_t *)kmalloc(sizeof(socket_t));
    if (!sock) return NULL;
    memset(sock, 0, sizeof(socket_t));

    sock->inode = vfs_get_next_inode();
    sock->domain   = domain;
    sock->local_addr.sin_family = domain;
    sock->type     = type;
    sock->protocol = is_tcp ? IPPROTO_TCP : (is_udp ? IPPROTO_UDP : protocol);
    sock->state    = SOCK_STATE_CREATED;
    waitqueue_init(&sock->waiting_threads);

    if (is_udp || is_raw) {
        /* Datagram buffer shared by UDP and RAW (ICMP) sockets */
        sock->proto_data.udp_data.recv_buffer_size = 4096;
        sock->proto_data.udp_data.recv_buffer =
            (uint8_t *)kmalloc(sock->proto_data.udp_data.recv_buffer_size);
        if (!sock->proto_data.udp_data.recv_buffer) { kfree(sock); return NULL; }
        sock->proto_data.udp_data.recv_data_len = 0;
        sock->proto_data.udp_data.count = 0;
    } else if (is_tcp) {
        sock->proto_data.tcp_tcb = tcp_create_tcb();
        if (!sock->proto_data.tcp_tcb) { kfree(sock); return NULL; }
    }

    uint64_t iflags = spinlock_acquire_irqsave(&sock_lock);
    sock->next    = active_sockets;
    active_sockets = sock;
    spinlock_release_irqrestore(&sock_lock, iflags);
    klog(LOG_INFO, "SOCKET: Created (%s).",
         is_tcp ? "TCP" : (is_raw ? "RAW/ICMP" : "UDP"));
    return sock;
}

/* ── sock_bind ───────────────────────────────────────────────────────────── */
int sock_bind(socket_t *sock, const socket_address_t *endpoint) {
    const sockaddr_in_t *addr = endpoint ? &endpoint->v4 : NULL;
    if (!sock || !addr || addr->sin_family != sock->domain || sock->state != SOCK_STATE_CREATED)
        return -EINVAL;
    socket_address_t bound = *endpoint;
    if (sock->domain == AF_INET6) {
        int rc = ipv6_bind_addr(&bound.v6);
        if (rc) return rc;
    }
    uint64_t flags = spinlock_acquire_irqsave(&sock_lock);
    sockaddr_in_t local = *addr;
    for (unsigned i = 0; i < 16384; i++) {
        if (!addr->sin_port) local.sin_port = __builtin_bswap16(49152 + i);
        socket_t *other = active_sockets;
        while (other && (other == sock || other->domain != sock->domain ||
               other->protocol != sock->protocol ||
               other->local_addr.sin_port != local.sin_port)) other = other->next;
        if (!other) {
            bound.v4.sin_port = local.sin_port;
            sock->local_endpoint = bound;
            sock->state = SOCK_STATE_BOUND;
            spinlock_release_irqrestore(&sock_lock, flags);
            return 0;
        }
        if (addr->sin_port) break;
    }
    spinlock_release_irqrestore(&sock_lock, flags);
    return -EADDRINUSE;
}

static int autobind(socket_t *sock) {
    socket_address_t local = {.v4.sin_family = sock->domain};
    return sock->state == SOCK_STATE_CREATED ? sock_bind(sock, &local) : 0;
}

/* ── sock_connect ────────────────────────────────────────────────────────── */
int sock_connect(socket_t *sock, const socket_address_t *endpoint) {
    if (!sock || !endpoint) return -EINVAL;
    const sockaddr_in_t *addr = &endpoint->v4;

    if (sock->protocol == IPPROTO_UDP) {
        int rc = autobind(sock);
        if (rc) return rc;
        socket_address_t local = sock->local_endpoint, peer = *endpoint;
        if (sock->domain == AF_INET6) {
            net_dev_t *dev;
            rc = ipv6_route(&local.v6, &peer.v6, &dev);
            if (rc) return rc;
        }
        sock->local_endpoint = local;
        sock->remote_endpoint = peer;
        sock->state = SOCK_STATE_CONNECTED;
        return 0;
    }
    if (sock->protocol == IPPROTO_TCP) {
        tcp_tcb_t *tcb = sock->proto_data.tcp_tcb;
        if (!tcb || sock->state == SOCK_STATE_LISTENING || sock->state == SOCK_STATE_CONNECTED)
            return -EINVAL;
        int ret = tcp_connect_tcb(tcb, addr->sin_addr, __builtin_bswap16(addr->sin_port));
        if (ret == 0) {
            memcpy(&sock->remote_addr, addr, sizeof(sockaddr_in_t));
            sock->state = SOCK_STATE_CONNECTED;
            sock->local_addr.sin_family = AF_INET;
            sock->local_addr.sin_port = __builtin_bswap16(tcb->local_port);
            sock->local_addr.sin_addr = tcb->local_ip;
            klog(LOG_INFO, "SOCKET: TCP connected.");
        } else {
            klog(LOG_ERROR, "SOCKET: TCP connect failed.");
        }
        return ret;
    }
    /* RAW (ICMP): record default destination, like unconnected UDP */
    memcpy(&sock->remote_addr, addr, sizeof(sockaddr_in_t));
    sock->state = SOCK_STATE_CONNECTED;
    return 0;
}

/* ── sock_send ───────────────────────────────────────────────────────────── */
int sock_send(socket_t *sock, const void *buf, size_t len, int flags) {
    if (!sock || !buf || len == 0) return -1;
    (void)flags;

    if (sock->protocol == IPPROTO_UDP) {
        return sock_sendto(sock, buf, len, flags, NULL);
    }
    if (sock->protocol == IPPROTO_TCP) {
        return tcp_send_tcb(sock->proto_data.tcp_tcb, buf, len);
    }
    return -1;
}

/* ── sock_recv ───────────────────────────────────────────────────────────── */
int sock_recv(socket_t *sock, void *buf, size_t len, int flags) {
    if (!sock || !buf || len == 0) return -1;
    (void)flags;

    if (sock->protocol == IPPROTO_UDP || sock->type == SOCK_RAW)
        return sock_recvfrom(sock, buf, len, flags, NULL, NULL);
    if (sock->protocol == IPPROTO_TCP) {
        return tcp_recv_tcb(sock->proto_data.tcp_tcb, buf, len);
    }
    return -1;
}

static bool matches6(const sockaddr_in6_t *bound, const sockaddr_in6_t *endpoint) {
    return bound->sin6_scope_id == endpoint->sin6_scope_id &&
           !memcmp(&bound->sin6_addr, &endpoint->sin6_addr, 16);
}

void sock_udp6_receive(const sockaddr_in6_t *src, const sockaddr_in6_t *dst,
                       const uint8_t *payload, size_t len) {
    static const struct in6_addr any = {0};
    uint64_t flags = spinlock_acquire_irqsave(&sock_lock);
    for (socket_t *s = active_sockets; s; s = s->next) {
        if (s->domain != AF_INET6 || s->protocol != IPPROTO_UDP ||
            s->local6.sin6_port != dst->sin6_port || s->state == SOCK_STATE_CLOSED)
            continue;
        if (memcmp(&s->local6.sin6_addr, &any, 16) && !matches6(&s->local6, dst)) continue;
        if (s->state == SOCK_STATE_CONNECTED &&
            (s->remote6.sin6_port != src->sin6_port || !matches6(&s->remote6, src))) continue;
        if (enqueue_locked(s, payload, len, 0, __builtin_bswap16(src->sin6_port))) {
            unsigned i = s->proto_data.udp_data.count - 1;
            s->proto_data.udp_data.packets[i].peer6 = *src;
            waitqueue_wakeup_all(&s->waiting_threads);
        }
        break;
    }
    spinlock_release_irqrestore(&sock_lock, flags);
}

/* ── Datagram send with explicit destination (sendto) ─────────────────── */
int sock_sendto(socket_t *sock, const void *buf, size_t len, int flags,
                const socket_address_t *endpoint) {
    const sockaddr_in_t *dest_addr = endpoint ? &endpoint->v4 : NULL;
    if (!sock || !buf || len == 0) return -EINVAL;
    (void)flags;

    if (sock->domain == AF_INET6) {
        if (!endpoint && sock->state != SOCK_STATE_CONNECTED) return -EDESTADDRREQ;
        int rc = autobind(sock);
        if (rc) return rc;
        sockaddr_in6_t src = sock->local6, dst = endpoint ? endpoint->v6 : sock->remote6;
        net_dev_t *dev;
        rc = ipv6_route(&src, &dst, &dev);
        if (rc) return rc;
        if (dev) return ipv6_udp_send(dev, &src, &dst, buf, len);
        if (len > 4096) return -EMSGSIZE;
        sock_udp6_receive(&src, &dst, buf, len);
        return (int)len;
    }
    if (sock->protocol == IPPROTO_UDP) {
        uint32_t dest = dest_addr ? dest_addr->sin_addr : sock->remote_addr.sin_addr;
        uint16_t dport = dest_addr ? dest_addr->sin_port : sock->remote_addr.sin_port;
        if (dest == 0) return -EDESTADDRREQ;
        if (!network_devices) return -ENETDOWN;
        if (len > 1472) return -EMSGSIZE;
        int rc = autobind(sock);
        if (rc) return rc;
        udp_send_packet(dest,
                        __builtin_bswap16(sock->local_addr.sin_port),
                        __builtin_bswap16(dport),
                        (const uint8_t *)buf, len);
        return (int)len;
    }
    if (sock->type == SOCK_RAW && sock->protocol == IPPROTO_ICMP) {
        uint32_t dest = dest_addr ? dest_addr->sin_addr : sock->remote_addr.sin_addr;
        if (dest == 0) return -EDESTADDRREQ;
        if (!network_devices) return -ENETDOWN;
        /* ping builds the full ICMP message (header + checksum) itself;
         * raw ICMP send is an IP datagram pass-through */
        ip_send_packet(network_devices, dest, IP_PROTOCOL_ICMP,
                       (const uint8_t *)buf, len);
        return (int)len;
    }
    if (sock->protocol == IPPROTO_TCP) return sock_send(sock, buf, len, flags);
    return -EINVAL;
}

/* ── Datagram receive with source (recvfrom) ───────────────────────────── */
int sock_recvfrom(socket_t *sock, void *buf, size_t len, int flags,
                  socket_address_t *src_addr, socklen_t *addrlen) {
    if (!sock || !buf || len == 0) return -EINVAL;
    (void)flags;

    if (sock->type == SOCK_RAW || sock->protocol == IPPROTO_UDP) {
        uint64_t deadline_ticks = 0;
        if (sock->recv_timeout_ms)
            deadline_ticks = timer_get_ticks() + ((uint64_t)sock->recv_timeout_ms + 9) / 10;
        for (;;) {
            if (sock->state == SOCK_STATE_CLOSED) return -EBADF;
            if (sock_should_abort()) return -EINTR;
            uint64_t iflags = spinlock_acquire_irqsave(&sock_lock);
            if (sock->proto_data.udp_data.count != 0) {
                if (src_addr && sock->domain == AF_INET6)
                    src_addr->v6 = sock->proto_data.udp_data.packets[0].peer6;
                size_t to_copy = sock_dgram_consume_locked(sock, buf, len);
                uint32_t src_ip = sock->recv_src_ip;
                uint16_t src_port = sock->recv_src_port;
                spinlock_release_irqrestore(&sock_lock, iflags);

                if (src_addr && sock->domain == AF_INET) {
                    src_addr->v4 = (sockaddr_in_t){.sin_family = AF_INET,
                        .sin_port = __builtin_bswap16(src_port), .sin_addr = src_ip};
                }
                if (addrlen) *addrlen = sock->domain == AF_INET6 ?
                                        sizeof(sockaddr_in6_t) : sizeof(sockaddr_in_t);
                return (int)to_copy;
            }
            spinlock_release_irqrestore(&sock_lock, iflags);

            sockets_poll_nics(); /* deliver pending packets before waiting */
            if (sock_should_abort()) return -EINTR;
            if (sock->proto_data.udp_data.count != 0) continue;

            if (deadline_ticks) {
                /* With a timeout we cannot block permanently: a blocked
                   thread is never woken to re-check its deadline (no
                   timer-based wakeup). Yield instead, staying runnable.
                   MUST mark ourselves READY: schedule() only scans for
                   READY threads, a RUNNING thread would starve. */
                if (timer_get_ticks() >= deadline_ticks) return -EAGAIN;
                get_current_thread()->state = THREAD_READY;
                schedule();
            } else {
                /* No timeout: proper block until packet/shutdown wake */
                waitqueue_add(&sock->waiting_threads, get_current_thread());
                if (sock->proto_data.udp_data.count != 0 || sock_should_abort()) {
                    waitqueue_cancel(&sock->waiting_threads,get_current_thread());
                    get_current_thread()->state = THREAD_READY;
                    continue;
                }
                get_current_thread()->state = THREAD_BLOCKED;
                schedule();
            }
        }
    }
    if (sock->protocol == IPPROTO_TCP) return sock_recv(sock, buf, len, flags);
    return -EINVAL;
}

/* ── sock_shutdown ─────────────────────────────────────────────────────── */
int sock_shutdown(socket_t *sock, int how) {
    if (!sock) return -EBADF;
    if (how != 0 && how != 1 && how != 2) return -EINVAL;
    if (sock->state != SOCK_STATE_CONNECTED) return -ENOTCONN;
    if (sock->protocol == IPPROTO_TCP && sock->proto_data.tcp_tcb) {
        tcp_close_tcb(sock->proto_data.tcp_tcb);
        sock->proto_data.tcp_tcb = NULL;
    }
    sock->state = SOCK_STATE_CLOSED;
    waitqueue_wakeup_all(&sock->waiting_threads);
    return 0;
}

/* ── sock_getsockname ─────────────────────────────────────────────────── */
int sock_getsockname(socket_t *sock, sockaddr_in_t *addr, socklen_t *addrlen) {
    if (!sock || !addr) return -EBADF;
    memcpy(addr, &sock->local_addr, sizeof(sockaddr_in_t));
    if (addrlen) *addrlen = sizeof(sockaddr_in_t);
    return 0;
}

/* ── sock_setsockopt ─────────────────────────────────────────────────── */
int sock_setsockopt(socket_t *sock, int level, int optname,
                    const void *optval, socklen_t optlen) {
    if (!sock) return -EBADF;
    if (level != SOL_SOCKET) return -ENOPROTOOPT;
    if (optlen < sizeof(struct timeval) || !optval) return -EINVAL;
    const struct timeval *tv = (const struct timeval *)optval;
    uint64_t ms = (uint64_t)tv->tv_sec * 1000 + ((uint64_t)tv->tv_usec + 999) / 1000;
    if (tv->tv_usec >= 1000000 || ms > UINT32_MAX) return -EINVAL;
    switch (optname) {
        case SO_RCVTIMEO: sock->recv_timeout_ms = ms; return 0;
        case SO_SNDTIMEO: sock->snd_timeout_ms = ms; return 0;
        default: return -ENOPROTOOPT;
    }
}

/* ── sock_listen / sock_accept (TCP server) ─────────────────────────────── */
int sock_listen(socket_t *sock, int backlog) {
    if (!sock || sock->protocol != IPPROTO_TCP) return -1;
    if (sock->state != SOCK_STATE_BOUND && sock->state != SOCK_STATE_LISTENING) return -EINVAL;
    sock->backlog_limit = backlog < 1 ? 1 : backlog > 16 ? 16 : backlog;
    sock->state = SOCK_STATE_LISTENING;
    klog(LOG_INFO, "SOCKET: TCP listening on port %d.", __builtin_bswap16(sock->local_addr.sin_port));
    return 0;
}

socket_t *sock_accept(socket_t *sock, sockaddr_in_t *addr) {
    if (!sock || sock->protocol != IPPROTO_TCP || sock->state != SOCK_STATE_LISTENING) {
        return NULL;
    }

    for (;;) {
        if (sock->state != SOCK_STATE_LISTENING || sock_should_abort()) return NULL;
        uint64_t iflags = spinlock_acquire_irqsave(&sock_lock);
        if (sock->backlog_count > 0) {
            socket_t *client_sock = sock->backlog_queue[0];
            for (int i = 0; i < sock->backlog_count - 1; i++) {
                sock->backlog_queue[i] = sock->backlog_queue[i + 1];
            }
            sock->backlog_count--;
            spinlock_release_irqrestore(&sock_lock, iflags);

            if (addr) {
                memcpy(addr, &client_sock->remote_addr, sizeof(sockaddr_in_t));
            }
            return client_sock;
        }
        spinlock_release_irqrestore(&sock_lock, iflags);

        sockets_poll_nics();
        if (sock_should_abort()) return NULL;
        if (sock->backlog_count > 0) continue;

        waitqueue_add(&sock->waiting_threads, get_current_thread());
        if (sock->backlog_count > 0 || sock_should_abort() || sock->state != SOCK_STATE_LISTENING) {
            waitqueue_cancel(&sock->waiting_threads,get_current_thread());
            get_current_thread()->state = THREAD_READY;
            continue;
        }
        get_current_thread()->state = THREAD_BLOCKED;
        schedule();
    }
}

/* ── sock_close ──────────────────────────────────────────────────────────── */
int sock_close(socket_t *sock) {
    if (!sock) return -1;

    uint64_t iflags = spinlock_acquire_irqsave(&sock_lock);
    socket_t **cur = &active_sockets;
    while (*cur) {
        if (*cur == sock) { *cur = sock->next; break; }
        cur = &(*cur)->next;
    }
    socket_t *pending_children[16];
    int pending_count = 0;
    if (sock->state == SOCK_STATE_LISTENING && sock->backlog_count > 0) {
        pending_count = sock->backlog_count;
        if (pending_count > 16) pending_count = 16;
        for (int i = 0; i < pending_count; i++) {
            pending_children[i] = sock->backlog_queue[i];
            sock->backlog_queue[i] = NULL;
        }
        sock->backlog_count = 0;
    }
    sock->state = SOCK_STATE_CLOSED;
    spinlock_release_irqrestore(&sock_lock, iflags);

    waitqueue_wakeup_all(&sock->waiting_threads);

    for (int i = 0; i < pending_count; i++) {
        if (pending_children[i]) {
            sock_close(pending_children[i]);
        }
    }

    if ((sock->protocol == IPPROTO_UDP ||
         (sock->type == SOCK_RAW && sock->protocol == IPPROTO_ICMP)) &&
        sock->proto_data.udp_data.recv_buffer)
        kfree(sock->proto_data.udp_data.recv_buffer);

    if (sock->protocol == IPPROTO_TCP && sock->proto_data.tcp_tcb)
        tcp_close_tcb(sock->proto_data.tcp_tcb);

    kfree(sock);
    klog(LOG_INFO, "SOCKET: Closed.");
    return 0;
}
