#!/usr/bin/env python3
"""Verify upstream source archives and prepare a private Gallium build tree."""
import argparse
import fcntl
import hashlib
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
from urllib.request import urlopen

SOURCES = (
    ('mesa-10.6.9', 'tar.xz',
     'b04c4de6280b863babc2929573da17218d92e9e4ba6272d548d135415723e8c3',
     ('https://archive.mesa3d.org/older-versions/10.x/10.6.9/',)),
    ('musl-1.2.5', 'tar.gz',
     'a9a118bbe84d8764da0ea0d28b3ab3fae8477fc7e4085d90102b8596fc7c75e4',
     ('https://distfiles.alpinelinux.org/distfiles/v3.22/', 'https://musl.libc.org/releases/')),
)
PORT = Path(__file__).resolve().parent


def digest(path):
    with path.open('rb') as stream:
        h = hashlib.sha256()
        for block in iter(lambda: stream.read(1024*1024), b''):
            h.update(block)
    return h.hexdigest()


def source_archive(cache, name, sha, mirrors, offline):
    archive = cache/name
    if archive.is_file():
        if digest(archive) == sha:
            return archive
        raise ValueError(f'Checksum failed for {archive}, expected {sha}')
    if offline:
        raise FileNotFoundError(f'Offline build needs {archive}')
    for url in mirrors:
        try:
            with tempfile.TemporaryDirectory(dir=cache) as tmp:
                candidate = Path(tmp)/name
                with urlopen(url+name, timeout=30) as src, candidate.open('wb') as dest:
                    shutil.copyfileobj(src, dest)
                if digest(candidate) != sha:
                    raise ValueError(f'Unexpected SHA-256 for {url}{name}')
                os.replace(candidate, archive)
            return archive
        except OSError as error:
            print(f'{url}{name}: {error}', flush=True)
    raise RuntimeError(f'Could not fetch {name}')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--cache', type=Path, default=Path(os.environ.get(
        'KYRO_DISTFILES', Path.home()/'.cache/kyroos/distfiles')))
    parser.add_argument('--offline', action='store_true')
    args = parser.parse_args()
    cache = args.cache.resolve()
    cache.mkdir(parents=True, exist_ok=True)
    with Path('.prepare.lock').open('a') as lock:
        fcntl.flock(lock, fcntl.LOCK_EX)
        lines = []
        for project, ext, sha, mirrors in SOURCES:
            archive = source_archive(cache, project+'.'+ext, sha, mirrors, args.offline)
            is_mesa = project.startswith('mesa-')
            patch = PORT/'no-jit.patch' if is_mesa else None
            receipt = sha + (' ' + digest(patch) if patch else '')
            key = hashlib.sha256(receipt.encode()).hexdigest()[:20]
            tree = Path(project+'-'+key)
            if not tree.is_dir():
                with tempfile.TemporaryDirectory(dir='.') as tmp:
                    subprocess.run(['tar', 'xf', archive, '-C', tmp], check=True)
                    folder = Path(tmp)/project
                    if patch:
                        subprocess.run(['patch', '-p1', '-i', patch], cwd=folder, check=True)
                    (folder/'.source-receipt').write_text(receipt+'\n')
                    folder.rename(tree)
            if (tree/'.source-receipt').read_text().strip() != receipt:
                raise ValueError(f'Invalid source receipt in {tree}')
            lines.append(f'{"MESA" if is_mesa else "MUSL"} := {tree}\n')
        # This file is also an object prerequisite. Switching source revisions
        # forces a recompile even when archive members retain old timestamps.
        config = Path('sources.mk')
        contents = ''.join(lines)
        if not config.exists() or config.read_text() != contents:
            tmp_config = config.with_suffix('.tmp')
            tmp_config.write_text(contents)
            tmp_config.replace(config)


if __name__ == '__main__':
    main()
