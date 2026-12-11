# Third-party source notices

## Mesa GLU projection utilities

[glu.c](userspace/lib/libgl/glu.c) is derived from `src/libutil/project.c` in the [Mesa GLU 9.0.3 release](https://archive.mesa3d.org/glu/glu-9.0.3.tar.xz). The SHA-256 of the source archive is `bd43fe12f374b1192eb15fe20e45ff456b9bc26ab57f0eee919f96ca0f8a330f`.

The file retains the SGI Free Software License B 2.0 and copyright. KyroOS uses its native calling convention, headers and cosine implementation. GL matrices are converted to single precision when submitted to the native GL implementation. Only GLU projection utilities are included. Mesa Gallium uses the separate port described below. Zink and Lavapipe remain porting targets.

## musl Internet address conversions

[inet.c](userspace/lib/libc/inet.c) adapts [inet_pton.c](https://git.musl-libc.org/cgit/musl/tree/src/network/inet_pton.c?h=v1.2.5) and [inet_ntop.c](https://git.musl-libc.org/cgit/musl/tree/src/network/inet_ntop.c?h=v1.2.5) from musl 1.2.5. The MIT notice is retained in the file. The port uses KyroOS headers, local ASCII and span checks, and temporary buffers to keep failed conversions from changing caller storage.

## Monocypher

[monocypher.c](userspace/lib/monocypher/monocypher.c) and [monocypher.h](userspace/lib/monocypher/monocypher.h) come from [Monocypher 4.0.3](https://monocypher.org/download/monocypher-4.0.3.tar.gz). The archive SHA-512 is `40904ada5c7ee4f7741733e38b69a30a4b0561cbffba5ffe7c2dce16136d540251ec0d9056ff606510d3b5b708fb8a40db7e0870d4a0b2dc17ba2bfb880f8965`. The original BSD-2-Clause or CC0 notice is retained. The account library uses Argon2id, constant-time comparison and memory clearing.

## zlib puff

The [gunzip port](ports/gunzip/README.md) includes Mark Adler's puff 2.3 from zlib 1.4. The upstream [license](ports/gunzip/puff.h) and source are preserved. The port guide records the archive checksum, compatibility header and bounds.

## Mbed TLS verification library

[Selected files](userspace/lib/mbedtls) from the official [Mbed TLS 3.6.8 release](https://github.com/Mbed-TLS/mbedtls/releases/tag/mbedtls-3.6.8) are distributed under the Apache 2.0 option of the [upstream license](userspace/lib/mbedtls/LICENSE). The source archive `mbedtls-3.6.8.tar.bz2` has SHA-256 `bc54b818e87f49c0b3281dd85d24adaede0e63b4e822e3fbd49c005a38b9595b`. Upstream C and header files are unmodified. KyroOS provides [configuration](userspace/lib/mbedtls/kyro_config.h), the verification adapter and trust policy. Plan a library upgrade before the announced end of the 3.6 support window in March 2027.

The two [ISRG trust anchors](https://letsencrypt.org/certificates/) are public DER certificates. SHA-256 of [Root X1](https://letsencrypt.org/certs/isrgrootx1.der) is `96bcec06264976f37460779acf28c5a7cfe8a3c0aae11a8ffcee05c0bddf08c6` and [Root X2](https://letsencrypt.org/certs/isrg-root-x2.der) is `69729b8e15a86efc177a57afb7171dfc64add28c2fca8cf1507e34453ccb1470`.

The bundled Sectigo Public Server Authentication Root E46 is the 574-byte self-signed DER certificate. Its SHA-256 is `c90f26f0fb1b4018b22227519b5ca2b53e2ca5b3be5cf18efe1bef47380c5383`. The certificate was compared byte for byte with NSS 3.135, which marks it as a trusted delegator for TLS server authentication. [Sectigo hierarchy and DER download](https://www.sectigo.com/knowledge-base/detail/Sectigo-new-Public-Roots-and-Issuing-CAs-Hierarchy) · [Mozilla NSS trust records](https://hg.mozilla.org/projects/nss/file/NSS_3_135_RTM/lib/ckfw/builtins/certdata.txt)

## musl UTC conversion

[utc.c](userspace/lib/libc/utc.c) adapts [musl 1.2.5 __secs_to_tm](https://git.musl-libc.org/cgit/musl/tree/src/time/__secs_to_tm.c?h=v1.2.5) with the MIT notice preserved, native clock access and UTC wrappers.

## GNU Bash and Mesa Gallium

GNU Bash 5.3.20 and GNU Readline are distributed under GPLv3 or later. The image carries the GNU and musl notices in /etc/bash-licenses. The [build recipe](ports/bash/README.md) identifies the source archive, official patches, private musl adaptation and scripts used to compile the static executable.

Mesa 10.6.9 Gallium softpipe, the OpenGL state tracker, the GLSL compiler and OSMesa use the upstream Mesa licenses. Programs link the shared KyroOS port of musl 1.2.5 statically. The [Mesa recipe](ports/mesa/README.md) lists the exact archives, hashes and target changes. The image includes the notices in /etc/mesa-licenses.

## BusyBox text utilities

The image includes BusyBox 1.37.0 `awk`, `od`, `sed` and `tr` under GPL version 2. Component-specific attributions and the upstream license are included in `/etc/textutils-licenses`. The binaries use the native musl runtime. [Source archive, configuration and reproducible build](ports/textutils/README.md)
