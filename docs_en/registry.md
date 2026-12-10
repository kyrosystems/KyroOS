# Publishing software in kpm-stable

Since build 1849 the default ISO and installed system include a verified [kpm-stable](https://github.com/kyrosystems/kpm-stable) snapshot. Run `kpm search` or `kpm show kyro-script-demo` offline immediately after login. With networking up, root can run `kpm install kyro-script-demo` before the first `kpm update`. The local `kyro-demo` also installs offline.

## From source to installation

The [main repository](https://github.com/kyrosystems/kpm-stable) stores metadata. The main branch holds `packages/NAME/VERSION/manifest.json`, a compiler and validation rules. The [index branch](https://github.com/kyrosystems/kpm-stable/tree/index) holds generated metadata. Publishers host the actual files.

[packages.json](https://raw.githubusercontent.com/kyrosystems/kpm-stable/index/packages.json) contains all versions. The [guest catalog](https://raw.githubusercontent.com/kyrosystems/kpm-stable/index/catalog.kpmidx) selects the highest numeric version for each name. For example, 1.10.0 follows 1.9.0. The manifests directory on index contains individual `.kpm` files for image builds.

## Verify the published example

Use root on build 1847 or later. In QEMU wait for `DHCP: BOUND!`. The source command prints the registry address and built-in pin.

```sh
kpm source
kpm update
kpm search kyro
kpm show kyro-script-demo
kpm install kyro-script-demo
kpm verify kyro-script-demo
kyro-script-demo demo
kpm remove kyro-script-demo
```

Look for `SCRIPT: Kyro OS / demo / 1` and `SCRIPT: loop ok`. Stop on a digest mismatch. Check revision, file size and exact bytes. When a new index replaces the old one, an older build should reject it. Use `kpm update TRUSTED_SHA256` for a separately verified new pin or `kpm update URL TRUSTED_SHA256` for a mirror. A checksum copied from the same unauthenticated connection cannot establish trust.

## Submit a version

1. Follow [the porting guide](porting_applications.md) and test in a clean guest. The current payload limit is 8 MiB. Use a static x86-64 ELF, executable script with a shebang or relocatable native module.
2. Publish the exact file as a GitHub Release asset or use an immutable raw URL pinned to a full commit ID. Verify downloaded bytes. Watch for line endings, newlines and transparent extraction. KPM installs one file without unpacking an archive.
3. Create `packages/NAME/VERSION/` in kpm-stable. This is the working manifest.

```json
{
  "name": "kyro-script-demo",
  "version": "1.0.0",
  "type": "bin",
  "description": "Exercise KyroOS shell arguments, conditionals and loops on Carbon 1842 or later.",
  "maintainer": "kyrosystems",
  "download_url": "https://raw.githubusercontent.com/kyrosystems/KyroOS/a4c217e21e8cc473f170e5befb3f0c814c9f3b46/etc/shellcheck.sh",
  "sha256": "d14e1b4f9dd5d314e75debbef0f1102290be209d0e5ee35dc9d09f57dabf429f"
}
```

4. Substitute name, version, type, maintainer, description, URL and SHA-256. Use up to 48 lowercase letters, digits and hyphens, starting with a letter or digit. Stable versions contain three decimal components without leading zeroes. Choose `bin` or `module`.
5. From a parent directory containing KyroOS, run these checks. Skip cloning if already checked out. Adjust directory case if needed.

```sh
git clone https://github.com/kyrosystems/kpm-stable.git
cd kpm-stable
python3 tools/test_registry.py
python3 tools/registry.py --verify-downloads
python3 tools/registry.py --check
(cd dist && sha256sum -c catalog.kpmidx.sha256)
cd ../KyroOS
python3 tools/kpm_repo.py ../kpm-stable/dist/manifests
make all KPM_REPO=../kpm-stable/dist/manifests
```

6. Submit the JSON in a pull request. Keep dist out of the PR. CI fetches into memory, checks file types and hashes and publishes index after merge. If a reputation key is configured, publication queries VirusTotal reports by digest. A missing report produces a warning. Manual review remains essential, especially for modules.
7. Check [Actions](https://github.com/kyrosystems/kpm-stable/actions), inspect the index and install from a clean VM. Publish new versions for changes in content and document rollback and minimum OS versions.

`KPM_REPO` replaces the embedded snapshot. Use the default build for tests requiring `kyro-demo`. To combine both sets, prepare a separate directory of `.kpm` files after checking for name collisions. The snapshot contains no executables.
