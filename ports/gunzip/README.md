# gunzip for KyroOS

The port combines the upstream DEFLATE decoder with a bounded gzip container reader and a native KyroOS command. Use the repository root on the build host.

```sh
python3 tools/kyrocc.py ports/gunzip/main.c ports/gunzip/gzip.c ports/gunzip/puff.c \
  -I ports/gunzip/compat -o build/ports/gunzip
sha256sum build/ports/gunzip
python3 tests/test_gunzip.py
python3 tests/console_smoke.py --network
```

The last command needs a current ISO. It starts a temporary local HTTP server, builds the binary, publishes an ephemeral catalog and installs the binary in a guest as a dependency of two packages. The test checks extraction and rejection of corrupt data and existing output files. The local test is independent of the public registry.

## Stable release 1.0.0

After DHCP, run `kpm install gunzip` and `kpm verify gunzip` as root in build 1858. The [manifest](https://github.com/kyrosystems/kpm-stable/blob/main/packages/gunzip/1.0.0/manifest.json) pins an immutable Git object in KyroOS. The [distribution tag](https://github.com/kyrosystems/KyroOS/tree/kpm-gunzip-1.0.0/ports/gunzip) preserves the corresponding sources, license and executable.

To reproduce the published 18,536-byte ELF on x86-64 Linux, use GCC 16.2.1 (20260810), GNU binutils 2.47 and NASM 3.02. Build from the original source revision in a fresh directory as follows.

```sh
git clone https://github.com/kyrosystems/KyroOS.git gunzip-release
cd gunzip-release
git checkout --detach be5a8cde50ad1d3bfd5ba3e51e2cb2b90195c374
python3 tools/kyrocc.py ports/gunzip/main.c ports/gunzip/gzip.c ports/gunzip/puff.c \
  -I ports/gunzip/compat -o build/ports/gunzip
echo 'adbfa1aff5f2c6b291e8efa472ce2019f92b773c3342fe0ae2da667095b3d956  build/ports/gunzip' | sha256sum -c -
```

In KyroOS run one of these commands with an existing input file.

```sh
gunzip -t /tmp/text.gz
gunzip -c /tmp/text.gz
gunzip /tmp/text.gz /tmp/text
```

The input and combined output each have an 8 MiB limit. All members, optional header CRCs, data CRCs and uncompressed lengths must pass before any output is written. Filenames in gzip headers are ignored. Input is preserved. The output path must be new. The decoder accepts concatenated members and rejects trailing garbage. This port covers decompression only. It has no compression or archive extraction commands.

## Source and notices

`puff.c` and `puff.h` are unchanged copies of Mark Adler's puff 2.3 from `contrib/puff` in the [zlib 1.4 source archive](https://zlib.net/fossils/zlib-1.4.tar.gz). The archive SHA-256 verified against the [zlib release page](https://zlib.net/) was `02dd159783677a749c04adbdd02b55b8a2bcc7e054f51b76b549199a916ad584`. Preserve the [copyright and license](puff.h). The private `compat/setjmp.h` uses GCC's built-in jumps only for puff's truncated-input handler. Do not install that header into a general sysroot.
