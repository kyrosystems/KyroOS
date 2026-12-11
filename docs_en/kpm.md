# KPM manifest repository

Since build 1849 the default ISO and installed system include a verified [kpm-stable](https://github.com/kyrosystems/kpm-stable) snapshot. Run `kpm search` or `kpm show kyro-script-demo` offline immediately after login. With networking up, root can run `kpm install kyro-script-demo` before the first `kpm update`. The local `kyro-demo` also installs offline.

## Install gunzip from stable

Build 1858 includes the gunzip 1.0.0 manifest. Log in as root and wait for DHCP. Run `kpm show gunzip`, `kpm install gunzip` and `kpm verify gunzip`. A regular user can then run `gunzip --help` or `gunzip -t /tmp/example.gz`. To extract, supply both an existing gzip file and a new output path. Live installs last until reboot. See the [build recipe and release checksum](../ports/gunzip/README.md).

The central catalog contains one `ID.kpm` per package. Store programs on release servers separately. [The sample](../packages/manifests/kyro-demo.kpm) points to a script already on the ISO so it also works offline. Run the following in a root session.

```sh
kpm search demo
kpm show kyro-demo
kpm install kyro-demo
kpm list
kyro-demo local
kpm verify kyro-demo
kpm upgrade kyro-demo
kpm remove kyro-demo
```

## Publish a catalog entry

Use five required ASCII fields and an optional `depends` field, up to 512 bytes total. Each field must be unique. Hash the exact payload with `sha256sum`. Example manifest

```ini
id=kyro-demo
version=1.0.1
type=bin
source=/etc/shellcheck.sh
sha256=8cbd46d43643a9f98970fb24b5366d7b775c754baec2b4f96f99333a04e5acda
```

Use an ID of up to 48 characters from letters, digits, dot, underscore or hyphen. Avoid leading dots, leading hyphens and consecutive dots. A version is a label up to 31 characters. `type=bin` installs one executable at `/usr/local/bin/ID` with 0755 mode. `type=module` writes `/lib/modules/ID.ko` with 0644 mode. Load it explicitly with [insmod](lkm.md). The source is an absolute guest path or an HTTP(S) URL. Each payload is limited to 8 MiB.

Validate with `python3 tools/kpm_repo.py /path/to/manifests`. To embed that checkout run `make all KPM_REPO=/path/to/manifests`. The default is `packages/manifests`. Boot imports the snapshot into `/etc/kpm`. To refresh one entry use `kpm update MANIFEST_URL SHA256` with the **manifest digest obtained separately from a trusted source**. Installation verifies the payload against the manifest. See [transport security](tls_https_status.md).

## Dependencies and rollback

Add one optional line to a local `.kpm` file or a catalog built by [kpm_repo.py](../tools/kpm_repo.py).

```ini
depends=gunzip,helper
```

Use up to 191 ASCII bytes for the comma-separated list of package IDs, without spaces, duplicates, empty entries or the package’s own ID. Existing five-field manifests remain compatible. In a new [stable registry](https://github.com/kyrosystems/kpm-stable) JSON manifest use `"depends": ["gunzip", "helper"]`. The compiler checks that referenced names exist and that the latest releases are acyclic. A legacy guest that only knows five fields rejects a catalog containing this extension.

Run `kpm show ID` to see direct dependencies. For `install` or `upgrade`, KPM follows installed records first, verifies their payloads, and looks up missing packages in `/etc/kpm`. It checks up to 128 distinct packages including the root. Cycles or missing manifests stop installation before any payload is written. Shared dependencies are installed once. An upgrade only changes the selected package. Existing dependencies satisfy references by name, regardless of version.

KPM installs dependencies before their parent. A failed operation attempts to remove newly installed packages in reverse order. Check any `rollback incomplete` message and inspect `kpm list`. Removal refuses a dependency referenced by an installed package. Remove its dependents first. Unused dependencies stay installed until explicitly removed. `kpm verify ID` checks the named payload.

Use `python3 tests/console_smoke.py --network` on a fresh ISO to exercise a shared dependency, cycles, missing entries, rollback, protected removal and the [gunzip port](../ports/gunzip/README.md). The test serves a temporary catalog from the host. It does not publish to the central registry.

## Recovery and limits

`kpm install /tmp/example.kpm` accepts a local manifest. Legacy `.kpkg` archives are unsupported by the new installer. Keep the payload separate and create a manifest for each executable. `upgrade` applies the selected manifest even if its version is older. It checks the existing file before writing. `verify` and `remove` read `/var/lib/kpm/ID.kpm`. Removal refuses to delete changed files. Live state disappears on reboot. Version constraints, automatic signing, crash recovery and simultaneous writers remain unsupported.


## Refresh multiple entries

Run `python3 tools/kpm_repo.py packages/manifests --catalog build/catalog.kpmidx` from the project root. Host the resulting file separately from the manifest checkout. Deliver its printed SHA-256 through a trusted channel. Run `kpm update URL SHA256` as root with that URL and digest. Search for an ID before installing it.

A catalog starts with ASCII `KPM1` and LF. Each record contains a two-byte unsigned little-endian length and the original manifest bytes. The limit is 128 entries per download. The client checks the pinned SHA-256, syntax and duplicate IDs before publication. It downloads payloads separately during installation.

### Replacing a network catalog

KPM stages the next generation under `/var/cache/kpm`. A single rename publishes it as `/etc/kpm/.catalog`. Readers see a complete generation. A failed transfer, checksum mismatch, capacity error or rename failure leaves the prior generation in place. Run `python3 tests/test_kpm_snapshot.py` on a host with a C compiler and OpenSSL development headers.

Each source is identified by its full URL. Refreshing that URL removes omitted IDs from search. Installed files and records under `/var/lib/kpm` stay intact. If a separate URL explicitly imports the same ID, the latest verified import owns it. A refresh of the first URL omitting that ID leaves the new owner's entry alone.

Local `/etc/kpm/ID.kpm` files remain supported. A network entry takes priority. Withdrawing it suppresses an older boot manifest with that ID until the next import. The seed file remains on disk. The combined store has a 512-entry limit including withdrawal markers. Files from older clients without source tracking count as local entries.

The internal `KPS1` file contains a checksum and source IDs. A validation failure blocks search and updates. Preserve the damaged file for diagnosis, restore a known good copy and run `kpm search`. Run writers sequentially because concurrent updates can lose changes. Atomic catalog publication does not extend to the installed payloads.

## Stable source

On builds 1847 and later, `kpm source` shows the catalog and built-in SHA-256. `kpm update` uses this pin. Supply a separately trusted new digest with `kpm update SHA256`. The [publishing walkthrough](registry.md) covers JSON, CI and a guest install from GitHub. The offline `kyro-demo` and public `kyro-script-demo` use distinct names.
