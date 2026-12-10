# IPv4 in QEMU and local IPv6

Boot with `make run` using E1000 and QEMU user networking. Wait for `DHCP: BOUND!` on serial, then run `ifconfig` in the guest. In the default QEMU network, 10.0.2.2 reaches host services. The guest loopback address is 127.0.0.1. No inbound port forwarding is needed for the [HTTP fixture](testing.md).

`posixcheck` exercises TCP listen, connect, accept and exchange plus UDP loopback. The native ABI currently takes IPv4 addresses in host order (`0x7f000001` for loopback) and ports in network order via `htons`. Each UDP socket holds up to 16 datagrams of up to 4096 bytes. A short receive discards the rest of that datagram.

If DHCP fails, inspect the emulated NIC and [kernel networking](../src/kernel/net.c). If loopback works but downloads fail, check the host listener and address before DNS. The tests use numeric addresses. External IPv6, TCP loss recovery and half-close handling remain incomplete. Review [TLS limits](tls_https_status.md) before downloading packages.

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

Binding accepts `::` and `::1`. Delivery is local to `::1` within the guest. External destinations return `ENETUNREACH` and TCP over IPv6 returns `EOPNOTSUPP`. The local queue holds up to 16 messages with a combined capacity of 4096 bytes. External connectivity still requires ICMPv6, NDP, routing and an IPv6 interface stack.

`inet_pton` and `inet_ntop` use network-order bytes. The new `sockaddr_in6` accepts them directly. To integrate with the existing IPv4 ABI use `ntohl` on `in_addr.s_addr` before assigning `sin_addr`. Use `htonl` for the reverse conversion. Run `python3 tests/test_inet.py` to compare against Python socket conversions and verify malformed-input rejection.

## DNS reply validation

The [DNS client](../src/kernel/dns.c) matches addresses, ports, random query ID and the original A/IN question. It checks name boundaries and CNAME ownership before selecting an IPv4 address. Without entropy it sends no query. Limits include eight pending requests, UDP port 5300 and 512-byte responses. An on-path attacker can still forge answers. DNSSEC, AAAA and TCP fallback remain open. Run `python3 tests/test_dns.py` on the host.
