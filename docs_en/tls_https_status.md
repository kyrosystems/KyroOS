# HTTPS trust boundary

The [experimental TLS client](../userspace/lib/libtls/tls13.c) does not establish a trusted X.509 chain and hostname identity. A successful handshake alone cannot authenticate a server. Keep passwords, tokens and sensitive data out of requests. The local HTTP test exercises transport and digest verification only.

For [KPM](kpm.md), get the manifest SHA-256 through a separate trusted channel. Pinning the manifest protects its payload digest. Downloading both the digest and the manifest through the same untrusted connection defeats this protection. Discard failed downloads and verify the source before retrying.

## What TLS 1.3 checks

The client bounds records, verifies the version, echoed session ID, X25519 share, message sequence and Finished. It rejects a zero shared secret, malformed certificate framing and transport EOF without close_notify. Parsing CertificateVerify does not yet include signature authentication. Keep secrets out of this transport until server authentication is complete.

## Entropy sources

`/dev/urandom` requests bytes from the [VirtIO-RNG driver](../src/kernel/virtio_rng.c) via transitional PCI. When the device is unavailable the kernel checks RDRAND support and the success flag of each instruction. When both sources fail, reads return `EIO`, TLS session creation fails and `passwd` cannot obtain a salt. Single reads are capped at 4096 bytes. Loop for larger requests and abort on error.

`make run` includes the RNG. With a custom QEMU launcher add `-device virtio-rng-pci,disable-modern=on,disable-legacy=off`. Use a trusted host, since it supplies entropy to the guest. Run `rngcheck` in KyroOS and look for `RNGCHECK: secure source ready`. On the host run `python3 tests/console_smoke.py --no-rng`. This omits the RNG and masks RDRAND, then checks for `EIO` and TLS rejection before ClientHello.

## TLS checks

Run `python3 tests/test_tls.py` with a C compiler, Python ssl and OpenSSL. It builds the actual client file with host socket adapters and creates an ephemeral local certificate. Acceptance of that certificate illustrates the trust limitation. The test also covers truncated streams and malformed messages. Separately, `python3 tests/console_smoke.py --stable` contacts public GitHub from inside QEMU and requires working networking and a matching built-in pin.
