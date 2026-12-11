# IPv4 and link-local IPv6 in QEMU

Boot with `make run` using E1000 and QEMU user networking. Wait for `DHCP: BOUND!` on serial, then run `ifconfig` in the guest. In the default QEMU network, 10.0.2.2 reaches host services. The guest loopback address is 127.0.0.1. No inbound port forwarding is needed for the [HTTP fixture](testing.md).

`posixcheck` exercises TCP listen, connect, accept and exchange plus UDP loopback. The native ABI currently takes IPv4 addresses in host order (`0x7f000001` for loopback) and ports in network order via `htons`. Each UDP socket holds up to 16 datagrams totaling at most 4096 bytes. A short receive discards the rest of that datagram.

If DHCP fails, inspect the emulated NIC and [kernel networking](../src/kernel/net.c). If loopback works but downloads fail, check the host listener and address before DNS. The tests use numeric addresses. IPv6 routing beyond the local link, TCP loss recovery and half-close handling remain incomplete. The [TLS client](tls_https_status.md) verifies X.509 certificates against three embedded roots in build 1859. The HTTPS guide lists the anchors and explains how to verify their fingerprints.

## IPv6 UDP loopback

Run `net6check`. It creates two `AF_INET6` sockets and an `AF_INET` socket sharing a port number. Expect `NET6CHECK: PASS address conversion and isolated UDP loopback`. The [complete example](../userspace/net6check/main.c) uses `bind`, `connect`, `getsockname`, `getpeername`, `sendto`, `recvfrom` and `poll`. Bind port zero and use `getsockname` to discover an automatically assigned port.

```c
#include <arpa/inet.h>

int bind_local(void) {
    struct sockaddr_in6 addr = {
        .sin6_family = AF_INET6,
        .sin6_port = htons(43434),
        .sin6_addr = IN6ADDR_LOOPBACK_INIT
    };
    int fd = socket(AF_INET6, SOCK_DGRAM, IPPROTO_UDP);
    if (fd < 0) return -1;
    if (bind(fd, &addr, sizeof(addr)) < 0) {
        close(fd);
        return -1;
    }
    return fd;
}
```

Binding accepts `::`, `::1` or a link-local address assigned to an interface. The wildcard `::` accepts both loopback and link-local traffic. The loopback path works without a NIC. Unsupported destinations return `ENETUNREACH` and TCP over IPv6 returns `EOPNOTSUPP`.

## IPv6 on an Ethernet link

The [kernel](../src/kernel/ipv6.c) builds a modified EUI-64 address from the NIC MAC. For example, `52:54:00:12:34:56` produces `fe80::5054:ff:fe12:3456`. At startup it sends a Neighbor Solicitation from `::` and waits one second for a duplicate. Wait for `IPv6: link-local ready on scope 1` in the serial log. A duplicate disables that address. Give each guest a distinct MAC before rebooting.

Use the scope number in `sin6_scope_id`. Physical interfaces are numbered from 1 in registration order. A zero scope works if only one usable interface matches. This example contacts a peer on the same Ethernet network. The peer must listen on UDP port 4242.

```c
#include <arpa/inet.h>

int send_link_local(void) {
    struct sockaddr_in6 peer = {
        .sin6_family = AF_INET6,
        .sin6_port = htons(4242),
        .sin6_scope_id = 1
    };
    if (inet_pton(AF_INET6, "fe80::2", &peer.sin6_addr) != 1) return -1;
    int fd = socket(AF_INET6, SOCK_DGRAM, 0);
    if (fd < 0) return -1;
    int sent = sendto(fd, "kyro6", 5, 0, &peer, sizeof(peer));
    close(fd);
    return sent;
}
```

With a 1500-byte MTU, the UDP payload limit is 1452 bytes. Larger messages return `EMSGSIZE`. Each interface caches eight neighbors for 30 seconds. During resolution, one pending datagram per peer is allowed. A second send to that peer returns `EAGAIN` and a full cache returns `ENOBUFS`. A successful send means the kernel accepted the datagram. After three unanswered probes the kernel drops it.

The guest answers unicast ICMPv6 Echo Requests and handles Neighbor Solicitations and Advertisements. It validates checksums, NDP hop limits and link-layer options. NDP does not authenticate peers. Global addresses, router advertisements, SLAAC prefixes, DHCPv6, forwarding, extension headers, fragmentation, TCP and AAAA lookups remain unsupported for IPv6.

### Isolated Ethernet test

On a Unix host with QEMU and a built ISO, run both commands from the repository root. Add `--iso path/to/image.iso` to select a specific image.

```sh
python3 tests/test_ipv6.py
python3 tests/test_ipv6.py --nic virtio
```

The [test](../tests/test_ipv6.py) connects QEMU to a Python peer with a private socket pair. It requires no TAP device, root privileges or Internet access. The first boot checks duplicate detection, rejects malformed NDP messages, sends bursts of echo requests and runs `net6check` and `net6check wire`. The latter expects the fixture peer at `fe80::2%1`. A second boot injects a conflicting address before activation. The VirtIO test uses the transitional PCI device with legacy I/O enabled.

`inet_pton` and `inet_ntop` use network-order bytes. The new `sockaddr_in6` accepts them directly. To integrate with the existing IPv4 ABI use `ntohl` on `in_addr.s_addr` before assigning `sin_addr`. Use `htonl` for the reverse conversion. Run `python3 tests/test_inet.py` to compare against Python socket conversions and verify malformed-input rejection.

## DNS reply validation

The [DNS client](../src/kernel/dns.c) matches addresses, ports, random query ID and the original A/IN question. It checks name boundaries and CNAME ownership before selecting an IPv4 address. Without entropy it sends no query. Limits include eight pending requests, UDP port 5300 and 512-byte responses. An on-path attacker can still forge answers. DNSSEC, AAAA and TCP fallback remain open. Run `python3 tests/test_dns.py` on the host.
