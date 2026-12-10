# gunzip for KyroOS

The port combines the upstream DEFLATE decoder with a bounded gzip container reader and a native KyroOS command. Use the repository root on the build host.

```sh
python3 tools/kyrocc.py ports/gunzip/main.c ports/gunzip/gzip.c ports/gunzip/puff.c \
  -I ports/gunzip/compat -o build/ports/gunzip
sha256sum build/ports/gunzip
python3 tests/test_gunzip.py
python3 tests/console_smoke.py --network
```

The last command needs a current ISO. It starts a temporary local HTTP server, builds the binary, publishes an ephemeral catalog and installs the binary in a guest as a dependency of two packages. The test checks extraction and rejection of corrupt data and existing output files. No public release is created. For independent distribution publish the executable on a trusted host and package it with a [KPM manifest](../../docs_en/kpm.md).

In KyroOS run one of these commands with an existing input file.

```sh
gunzip -t /tmp/text.gz
gunzip -c /tmp/text.gz
gunzip /tmp/text.gz /tmp/text
```

The input and combined output each have an 8 MiB limit. All members, optional header CRCs, data CRCs and uncompressed lengths must pass before any output is written. Filenames in gzip headers are ignored. Input is preserved. The output path must be new. The decoder accepts concatenated members and rejects trailing garbage. This port covers decompression only. It has no compression or archive extraction commands.

## Source and notices

`puff.c` and `puff.h` are unchanged copies of Mark Adler's puff 2.3 from `contrib/puff` in the [zlib 1.4 source archive](https://zlib.net/fossils/zlib-1.4.tar.gz). The archive SHA-256 verified against the [zlib release page](https://zlib.net/) was `02dd159783677a749c04adbdd02b55b8a2bcc7e054f51b76b549199a916ad584`. Preserve the [copyright and license](puff.h). The private `compat/setjmp.h` uses GCC's built-in jumps only for puff's truncated-input handler. Do not install that header into a general sysroot.
