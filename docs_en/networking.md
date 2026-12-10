# IPv4 in QEMU

Boot with `make run` using E1000 and QEMU user networking. Wait for `DHCP: BOUND!` on serial, then run `ifconfig` in the guest. In the default QEMU network, 10.0.2.2 reaches host services. The guest loopback address is 127.0.0.1. No inbound port forwarding is needed for the [HTTP fixture](testing.md).

`posixcheck` exercises TCP listen, connect, accept and exchange plus UDP loopback. The native ABI currently takes IPv4 addresses in host order (`0x7f000001` for loopback) and ports in network order via `htons`. Each UDP socket holds up to 16 datagrams of up to 4096 bytes. A short receive discards the rest of that datagram.

If DHCP fails, inspect the emulated NIC and [kernel networking](../src/kernel/net.c). If loopback works but downloads fail, check the host listener and address before DNS. The tests use numeric addresses. IPv6, TCP loss recovery and half-close handling remain incomplete. Review [TLS limits](tls_https_status.md) before downloading packages.
