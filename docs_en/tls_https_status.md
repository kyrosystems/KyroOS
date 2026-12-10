# HTTPS trust boundary

The [experimental TLS client](../userspace/lib/libtls/tls13.c) does not establish a trusted X.509 chain and hostname identity. A successful handshake alone cannot authenticate a server. Keep passwords, tokens and sensitive data out of requests. The local HTTP test exercises transport and digest verification only.

For [KPM](kpm.md), get the manifest SHA-256 through a separate trusted channel. Pinning the manifest protects its payload digest. Downloading both the digest and the manifest through the same untrusted connection defeats this protection. Discard failed downloads and verify the source before retrying.

## What TLS 1.3 checks

The client bounds records, verifies the version, echoed session ID, X25519 share, message sequence and Finished. It rejects a zero shared secret, malformed certificate framing and transport EOF without close_notify. Parsing CertificateVerify does not yet include signature authentication. Without RDRAND the kernel may use a weak fallback generator. Keep secrets out of this transport.

Run `python3 tests/test_tls.py` with a C compiler, Python ssl and OpenSSL. It builds the actual client file with host socket adapters and creates an ephemeral local certificate. Acceptance of that certificate illustrates the trust limitation. The test also covers truncated streams and malformed messages. Separately, `python3 tests/console_smoke.py --stable` contacts public GitHub from inside QEMU and requires working networking and a matching built-in pin.
