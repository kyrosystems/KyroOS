# IPv4 and IPv6 routing in QEMU

Boot with `make run` using E1000 and QEMU user networking. Wait for `DHCP: BOUND!` on serial, then run `ifconfig` in the guest. In the default QEMU network, 10.0.2.2 reaches host services. The guest loopback address is 127.0.0.1. No inbound port forwarding is needed for the [HTTP fixture](testing.md).

`posixcheck` exercises TCP listen, connect, accept and exchange plus UDP loopback. The native ABI currently takes IPv4 addresses in host order (`0x7f000001` for loopback) and ports in network order via `htons`. Each UDP socket holds up to 16 datagrams totaling at most 4096 bytes. A short receive discards the rest of that datagram.

If DHCP fails, inspect the emulated NIC and [kernel networking](../src/kernel/net.c). If loopback works but downloads fail, check the host listener and address before DNS. The tests use numeric addresses. TCP loss recovery and half-close handling remain incomplete. The [TLS client](tls_https_status.md) verifies X.509 certificates against three embedded roots in build 1859. The HTTPS guide lists the anchors and explains how to verify their fingerprints.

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

Binding accepts `::`, `::1` or an active link-local, global or unique-local address assigned to an interface. The wildcard `::` accepts loopback and interface traffic. The loopback path works without a NIC. Unsupported destinations return `ENETUNREACH` and TCP over IPv6 returns `EOPNOTSUPP`.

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

The guest answers unicast ICMPv6 Echo Requests and handles Neighbor Solicitations and Advertisements. It validates checksums, NDP hop limits and link-layer options. NDP does not authenticate peers. Extension headers and fragment reassembly for local delivery remain unsupported.

### Isolated Ethernet test

On a Unix host with QEMU and a built ISO, run both commands from the repository root. Add `--iso path/to/image.iso` to select a specific image.

```sh
python3 tests/test_ipv6.py
python3 tests/test_ipv6.py --nic virtio
```

The [test](../tests/test_ipv6.py) connects QEMU to a Python peer with a private socket pair. It requires no TAP device, root privileges or Internet access. The first boot checks duplicate detection, rejects malformed NDP messages, sends bursts of echo requests and runs `net6check` and `net6check wire`. The latter expects the fixture peer at `fe80::2%1`. A second boot injects a conflicting address before activation. The VirtIO test uses the transitional PCI device with legacy I/O enabled.

`inet_pton` and `inet_ntop` use network-order bytes. The new `sockaddr_in6` accepts them directly. To integrate with the existing IPv4 ABI use `ntohl` on `in_addr.s_addr` before assigning `sin_addr`. Use `htonl` for the reverse conversion. Run `python3 tests/test_inet.py` to compare against Python socket conversions and verify malformed-input rejection.

## Automatic IPv6 host configuration

On a host with forwarding off, router discovery starts when its link-local address is ready. KyroOS sends up to three Router Solicitations on each Ethernet link. A router can also send periodic Router Advertisements. With a /64 autonomous prefix the host builds an address using the interface identifier, performs duplicate detection and then makes it available to sockets. Run `ip6 show 1` to see the active address and effective gateway. Run `ip6 auto 1` to see the remaining lifetimes in seconds.

```sh
ip6 show 1
ip6 auto 1
```

With a custom QEMU launcher, use `-netdev user,id=n0,ipv6-net=fd42:4b79:726f::/64 -device e1000,netdev=n0`. After startup the address should start with `fd42:4b79:726f:` and the gateway should be link-local. In this configuration QEMU itself advertises the prefix. Connectivity beyond the QEMU network also depends on the host's IPv6 configuration.

The host accepts advertisements from link-local sources with Hop Limit 255 after validating the checksum and options. Each interface tracks up to four advertising routers and four on-link prefixes. A router lifetime of zero withdraws that router. A manual gateway takes precedence, then the host selects a live advertisement by router preference. Manual addresses also take precedence over the single supported SLAAC address. The L flag controls on-link routing independently of the A flag for address creation.

When the preferred lifetime expires, `ip6 auto SCOPE` displays `SLAAC deprecated`. Applications may still use the address until its valid lifetime expires. The RFC 4862 two-hour rule applies to shortened unauthenticated validity announcements. A displayed lifetime of 4294967295 means infinite. Turning discovery off with `ip6 auto SCOPE off` discards learned addresses, routes and lifetimes on that interface. Restore discovery with `ip6 auto SCOPE on`. Enabling packet forwarding selects router mode and clears host discovery state. A router can announce its manually configured /64 on interfaces explicitly enabled by an administrator. [Neighbor Discovery](https://www.rfc-editor.org/rfc/rfc4861) · [Stateless Address Autoconfiguration](https://www.rfc-editor.org/rfc/rfc4862)

```sh
python3 tests/test_ipv6_autoconf.py --kvm --iso FILE.iso
python3 tests/test_ipv6_autoconf.py --kvm --slirp --iso FILE.iso
```

The first run uses a controlled Ethernet peer and checks DAD, UDP over the discovered route, router preference, expiration, withdrawal and manual overrides. The second uses the router built into QEMU user networking. Both also exercise long and infinite lifetimes with a host-side test clock.

## Static IPv6 routing

In KyroOS, scope numbers identify Ethernet interfaces in registration order. Check each link with `ip6 show 1` or `ip6 show 2`. Assign one global unicast or unique-local address per interface as root. The prefix length can be 1 through 128. Wait for the state to change from `tentative` to `ready` after duplicate detection. A conflicting address stays `duplicate` until reconfigured.

For a host on the `fd42:1::/64` network, use the actual address of a router on the same link as the gateway. This example assumes that router owns `fe80::9`.

```sh
ip6 addr 1 fd42:1::20 64
ip6 via 1 fe80::9
ip6 show 1
```

A KyroOS router can join two independent virtual Ethernet networks. Assign one address on each and enable forwarding. Configure hosts in each network to use the router's link-local address on their own segment as their gateway. `ip6 show SCOPE` displays that address. All configuration lasts until reboot.

```sh
ip6 addr 1 fd42:1::1 64
ip6 addr 2 fd42:2::1 64
ip6 forward on
```

Connected prefixes are installed when their addresses become ready. For a third subnet behind a different router, install a network route. The next hop must be a link-local address on the specified Ethernet segment. Each interface holds eight additional routes. The most specific prefix wins, with a directly connected route preferred at equal length. An ambiguous route across interfaces requires a bound source or explicit scope.

```sh
ip6 route 2 fd42:3:: 64 fe80::7
ip6 routes 2
ip6 del 2 fd42:3:: 64
ip6 via 1 none
ip6 forward off
```

Remove a manual address with `ip6 addr SCOPE none`. An unexpired SLAAC address can then take its place if discovery is enabled. Reading configuration is available to ordinary users. Transit is disabled at boot. Forwarding preserves the IPv6 traffic class, flow label and payload, decrements Hop Limit, and resolves the outgoing neighbor with NDP. The router returns rate-limited ICMPv6 Time Exceeded, Destination Unreachable or Packet Too Big when it has a reverse route. Link-local packets stay on their original segment. Host applications currently use UDP and ICMPv6 Echo. DHCPv6, host TCP over IPv6, AAAA and path MTU discovery still require implementation.

Run `python3 tests/test_ipv6_routing.py --kvm --iso FILE.iso` on Linux. Omit `--kvm` for QEMU software emulation. The test boots a guest with one E1000 NIC and one VirtIO NIC, each connected to a separate private Ethernet peer. It checks address conflicts, two-way transit, hop expiry, default and more-specific routes, route removal and a connected UDP socket exchanging data with an off-link endpoint. It needs no TAP devices, Internet access or host routing changes.

### Advertise a routed /64 to hosts

On a KyroOS router, run the following as root after configuring `fd42:1::1/64` and `fd42:2::1/64` and enabling forwarding. Use `ip6 show SCOPE` to confirm that both addresses have completed duplicate detection. Enable announcements independently on each interface.

```sh
ip6 advertise 1 on
ip6 advertise 2 on
ip6 advertise 1
```

A host with discovery enabled receives the on-link and autonomous flags, derives its own address in that /64, and installs the router's link-local address as its default gateway. The router sends initial advertisements, answers Router Solicitations and then announces at randomized intervals between 10 and 30 seconds. The default router lifetime is 90 seconds. Prefix validity is 3600 seconds and the preferred lifetime is 1800 seconds.

Run `ip6 advertise SCOPE off` to retire a prefix on one interface. Reconfiguring its address also stops advertisements. Disabling forwarding stops advertisements on every interface. The router sends three final multicast advertisements, at least three seconds apart, with zero router and prefix lifetimes. Hosts withdraw the default and deprecate the address under the RFC 4862 lifetime rules. Wait for `ip6 advertise SCOPE` to report zero pending withdrawals before advertising a different prefix.

Run `python3 tests/test_ipv6_advertise.py --kvm --iso FILE.iso` to inspect solicited, periodic and final advertisements and exercise three KyroOS guests. Two ordinary-user endpoints learn different prefixes and exchange UDP through a guest router. Disabling the router withdraws the default on both endpoints. All Ethernet links are private QEMU socket pairs.

## DNS reply validation

The [DNS client](../src/kernel/dns.c) matches addresses, ports, random query ID and the original A/IN question. It checks name boundaries and CNAME ownership before selecting an IPv4 address. Without entropy it sends no query. Limits include eight pending requests, UDP port 5300 and 512-byte responses. An on-path attacker can still forge answers. DNSSEC, AAAA and TCP fallback remain open. Run `python3 tests/test_dns.py` on the host.
