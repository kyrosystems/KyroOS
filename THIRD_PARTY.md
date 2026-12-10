# Third-party source notices

## Mesa GLU projection utilities

[glu.c](userspace/lib/libgl/glu.c) is derived from `src/libutil/project.c` in the [Mesa GLU 9.0.3 release](https://archive.mesa3d.org/glu/glu-9.0.3.tar.xz). The SHA-256 of the source archive is `bd43fe12f374b1192eb15fe20e45ff456b9bc26ab57f0eee919f96ca0f8a330f`.

The file retains the SGI Free Software License B 2.0 and copyright. KyroOS uses its native calling convention, headers and cosine implementation. GL matrices are converted to single precision when submitted to the native GL implementation. Only GLU projection utilities are included. Mesa Gallium, Zink and Lavapipe are separate porting targets.

## musl Internet address conversions

[inet.c](userspace/lib/libc/inet.c) adapts [inet_pton.c](https://git.musl-libc.org/cgit/musl/tree/src/network/inet_pton.c?h=v1.2.5) and [inet_ntop.c](https://git.musl-libc.org/cgit/musl/tree/src/network/inet_ntop.c?h=v1.2.5) from musl 1.2.5. The MIT notice is retained in the file. The port uses KyroOS headers, local ASCII and span checks, and temporary buffers to keep failed conversions from changing caller storage.

## Monocypher

[monocypher.c](userspace/lib/monocypher/monocypher.c) and [monocypher.h](userspace/lib/monocypher/monocypher.h) come from [Monocypher 4.0.3](https://monocypher.org/download/monocypher-4.0.3.tar.gz). The archive SHA-512 is `40904ada5c7ee4f7741733e38b69a30a4b0561cbffba5ffe7c2dce16136d540251ec0d9056ff606510d3b5b708fb8a40db7e0870d4a0b2dc17ba2bfb880f8965`. The original BSD-2-Clause or CC0 notice is retained. The account library uses Argon2id, constant-time comparison and memory clearing.

## zlib puff

The [gunzip port](ports/gunzip/README.md) includes Mark Adler's puff 2.3 from zlib 1.4. The upstream [license](ports/gunzip/puff.h) and source are preserved. The port guide records the archive checksum, compatibility header and bounds.
