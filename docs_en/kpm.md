# KPM manifest repository

Since build 1849 the default ISO and installed system include a verified [kpm-stable](https://github.com/kyrosystems/kpm-stable) snapshot. Run `kpm search` or `kpm show kyro-script-demo` offline immediately after login. With networking up, root can run `kpm install kyro-script-demo` before the first `kpm update`. The local `kyro-demo` also installs offline.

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

Use five unique ASCII fields, up to 512 bytes total. Hash the exact payload with `sha256sum`. Example manifest

```ini
id=kyro-demo
version=1.0.0
type=bin
source=/etc/shellcheck.sh
sha256=d14e1b4f9dd5d314e75debbef0f1102290be209d0e5ee35dc9d09f57dabf429f
```

Use an ID of up to 48 characters from letters, digits, dot, underscore or hyphen. Avoid leading dots, leading hyphens and consecutive dots. A version is a label up to 31 characters. `type=bin` installs one executable at `/usr/local/bin/ID` with 0755 mode. `type=module` writes `/lib/modules/ID.ko` with 0644 mode. Load it explicitly with [insmod](lkm.md). The source is an absolute guest path or an HTTP(S) URL. Each payload is limited to 8 MiB.

Validate with `python3 tools/kpm_repo.py /path/to/manifests`. To embed that checkout run `make all KPM_REPO=/path/to/manifests`. The default is `packages/manifests`. Boot imports the snapshot into `/etc/kpm`. To refresh one entry use `kpm update MANIFEST_URL SHA256` with the **manifest digest obtained separately from a trusted source**. Installation verifies the payload against the manifest. See [transport security](tls_https_status.md).

## Recovery and limits

`kpm install /tmp/example.kpm` accepts a local manifest. Legacy `.kpkg` archives are unsupported by the new installer. Keep the payload separate and create a manifest for each executable. `upgrade` applies the selected manifest even if its version is older. It checks the existing file before writing. `verify` and `remove` read `/var/lib/kpm/ID.kpm`. Removal refuses to delete changed files. Live state disappears on reboot. There is no dependency solver, automatic signing, transaction journal or simultaneous writer support.


## Refresh multiple entries

Run `python3 tools/kpm_repo.py packages/manifests --catalog build/catalog.kpmidx` from the project root. Host the resulting file separately from the manifest checkout. Deliver its printed SHA-256 through a trusted channel. Run `kpm update URL SHA256` as root with that URL and digest. Search for an ID before installing it.

A catalog starts with ASCII `KPM1` and LF. Each record contains a two-byte unsigned little-endian length and the original manifest bytes. The limit is 128 entries per download. The client verifies the entire digest, checks syntax and duplicate IDs, then stages all entries before publishing them by rename. IDs omitted from an update remain searchable. A failed rename can leave a partly refreshed catalog. Retry the pinned update. No payloads are present in the catalog.

## Stable source

On builds 1847 and later, `kpm source` shows the catalog and built-in SHA-256. `kpm update` uses this pin. Supply a separately trusted new digest with `kpm update SHA256`. The [publishing walkthrough](registry.md) covers JSON, CI and a guest install from GitHub. The offline `kyro-demo` and public `kyro-script-demo` use distinct names.
