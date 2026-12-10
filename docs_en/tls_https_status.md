# HTTPS trust boundary

The [experimental TLS client](../userspace/lib/libtls/tls13.c) does not establish a trusted X.509 chain and hostname identity. A successful handshake alone cannot authenticate a server. Keep passwords, tokens and sensitive data out of requests. The local HTTP test exercises transport and digest verification only.

For [KPM](kpm.md), get the manifest SHA-256 through a separate trusted channel. Pinning the manifest protects its payload digest. Downloading both the digest and the manifest through the same untrusted connection defeats this protection. Discard failed downloads and verify the source before retrying.
