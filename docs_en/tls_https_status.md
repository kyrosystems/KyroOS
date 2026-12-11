# HTTPS server authentication

Since build 1854 the [TLS 1.3 client](../userspace/lib/libtls/tls13.c) authenticates servers for curl, wget and KPM downloads. Wait for DHCP, check UTC with `date`, then run `kpm update` as root. The catalog still requires its pinned SHA-256. On mismatch check the release and obtain any replacement digest through an independent trusted channel.

## Handshake checks

The [verifier](../userspace/lib/libtls/verify.c) uses Mbed TLS 3.6.8. Before application data it checks the X.509 chain, subject alternative name for the requested host, UTC validity dates, key purpose and local key distrust. Certificates without SAN are rejected. The leaf key must authenticate CertificateVerify over the handshake transcript hash. Supported schemes include RSA-PSS with SHA-256/384/512 and ECDSA P-256/SHA-256 or P-384/SHA-384.

The client checks the version, echoed session ID, X25519 share, message sequence and Finished. It rejects a zero shared secret, malformed records and transport EOF without close_notify. When following HTTPS redirects the tools require an absolute https:// URL. Include the scheme explicitly. Plain HTTP sends cleartext.

## Configuring trust in an image

Build 1859 trusts three public roots. ISRG Root X1 and X2 cover Let’s Encrypt chains. The added Sectigo Public Server Authentication Root E46 validates the E36 chain presented by `github.com` on 11 December 2026. Its DER SHA-256 is `c90f26f0fb1b4018b22227519b5ca2b53e2ca5b3be5cf18efe1bef47380c5383`. The bundled certificate matches the server-authentication anchor in Mozilla NSS 3.135 byte for byte. [ISRG certificates](https://letsencrypt.org/certificates/) · [Sectigo hierarchy](https://www.sectigo.com/knowledge-base/detail/Sectigo-new-Public-Roots-and-Issuing-CAs-Hierarchy) · [NSS trust records](https://hg.mozilla.org/projects/nss/file/NSS_3_135_RTM/lib/ckfw/builtins/certdata.txt)

Sites using other roots may work in a host browser and fail in KyroOS. Incorrect VM time, missing intermediates and unsupported signatures can also cause failure. Inspect the chain and the local anchor on the host with

```sh
openssl s_client -connect raw.githubusercontent.com:443 -servername raw.githubusercontent.com -showcerts </dev/null
openssl x509 -inform DER -in userspace/lib/mbedtls/roots/isrg1.der -noout -subject -fingerprint -sha256
```

To add a trusted CA, first verify its fingerprint independently. Store one DER root certificate in `userspace/lib/mbedtls/roots/` and list it explicitly in `TLS_ROOTS` in the [Makefile](../userspace/Makefile). Remove an anchor from the list to withdraw trust. Never import an endpoint certificate from a failed handshake as a workaround.

To distrust a key, put its 64 hexadecimal SHA-256 digits on a separate line in [distrust.sha256](../userspace/lib/mbedtls/distrust.sha256). For a PEM certificate compute the SubjectPublicKeyInfo digest using

```sh
openssl x509 -in certificate.pem -pubkey -noout | openssl pkey -pubin -outform DER | sha256sum
```

Run `make all`, boot the new image and rebuild existing static applications after a policy change. The block applies throughout the chain, including reissued certificates using the same key. Online CRL and OCSP updates are unavailable. Trust policy is compiled into applications. Running processes keep their old policy. The protocol implementation remains experimental. Keep private data and tokens out of requests.

## Entropy sources

`/dev/urandom` requests bytes from the [VirtIO-RNG driver](../src/kernel/virtio_rng.c) via transitional PCI. When the device is unavailable the kernel checks RDRAND support and the success flag of each instruction. When both sources fail, reads return `EIO`, TLS session creation fails and `passwd` cannot obtain a salt. Single reads are capped at 4096 bytes. Loop for larger requests and abort on error.

`make run` includes the RNG. With a custom QEMU launcher add `-device virtio-rng-pci,disable-modern=on,disable-legacy=off`. Use a trusted host, since it supplies entropy to the guest. Run `rngcheck` in KyroOS and look for `RNGCHECK: secure source ready`. On the host run `python3 tests/console_smoke.py --no-rng`. This omits the RNG and masks RDRAND, then checks for `EIO` and TLS rejection before ClientHello.

## Checks

- `python3 tests/test_tls.py` builds the client with an isolated ephemeral root. It tests OpenSSL, wrong names, dates, SAN, usage, blocked keys, self-signed chains and tampered signatures and transcripts. Install a C compiler and Python with ssl and cryptography.
- `python3 tests/test_utc.py` tests calendar conversion, leap years and the 2038 boundary.
- `python3 tests/console_smoke.py --stable --kvm` downloads `https://github.com/robots.txt` from the guest and checks package installation and catalog refresh through the stable registry.
- `python3 tests/console_smoke.py --tls-clock --kvm` starts a disposable VM in 2010. Expect TCP connection followed by TLS rejection before saving a file. The host clock is unchanged.
