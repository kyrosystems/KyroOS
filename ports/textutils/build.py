#!/usr/bin/env python3
"""Build a four-command BusyBox against the native KyroOS musl SDK."""
import argparse
import fcntl
import hashlib
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile

PORT = Path(__file__).resolve().parent
ROOT = PORT.parents[1]
sys.path.insert(0, str(PORT.parent/'mesa'))
from prepare import digest, source_archive

VERSION = 'busybox-1.37.0'
SHA256 = '3311dff32e746499f4df0d5df04d7eb396382d7e108bb9250e7b519b837043a4'
MIRRORS = ('https://busybox.net/downloads/', 'https://distfiles.alpinelinux.org/distfiles/v3.22/')
COMMANDS = ('awk', 'od', 'sed', 'tr')
FEATURES = ('AWK', 'FEATURE_AWK_LIBM', 'OD', 'SED', 'TR', 'FEATURE_TR_CLASSES',
            'FEATURE_TR_EQUIV', 'DESKTOP', 'STATIC', 'SHOW_USAGE', 'FEATURE_VERBOSE_USAGE',
            'SH_IS_NONE')


def toolchain(work, sdk, musl):
    # GCC specs cannot quote whitespace in their search paths. Use temporary
    # symlinks to the relocatable target SDK and upstream's own specs template.
    inc, lib = work/'include', work/'lib'
    inc.symlink_to(sdk/'include', target_is_directory=True)
    lib.mkdir()
    for name in ('crt1.o', 'crti.o', 'crtn.o', 'libc.a'):
        (lib/name).symlink_to(sdk/'lib'/name)
    (lib/'Scrt1.o').symlink_to('crt1.o')
    # musl includes these APIs inside libc; these are its normal empty aliases.
    for name in ('libm.a', 'librt.a', 'libcrypt.a'):
        subprocess.run(['ar', 'rcs', lib/name], check=True)
    specs = work/'musl.specs'
    with specs.open('w') as stream:
        subprocess.run(['sh', musl/'tools/musl-gcc.specs.sh', inc, lib,
                        '/lib/ld-musl-x86_64.so.1'], check=True, stdout=stream)
    compiler = work/'musl-gcc'
    compiler.write_text(f'#!/bin/sh\nexec gcc -specs={specs} "$@"\n')
    compiler.chmod(0o755)
    return compiler


def build(archive, sdk, musl, output, jobs, log):
    with tempfile.TemporaryDirectory(prefix='kyro-textutils-', dir='/tmp') as tmp:
        work = Path(tmp)
        subprocess.run(['tar', 'xf', archive, '-C', work], check=True)
        src = work/VERSION
        cc = toolchain(work, sdk, musl)
        env = os.environ.copy()
        env.update(MAKEFLAGS='', MFLAGS='', LC_ALL='C', KCONFIG_NOTIMESTAMP='1',
                   SOURCE_DATE_EPOCH='0')
        def make(*args):
            subprocess.run(['make', '-s', '-j'+str(jobs), *args], cwd=src, env=env,
                           stdin=subprocess.DEVNULL, stdout=log, stderr=subprocess.STDOUT, check=True)

        make('allnoconfig')
        config = src/'.config'
        contents = config.read_text().replace('CONFIG_SH_IS_ASH=y', '# CONFIG_SH_IS_ASH is not set')
        for feature in FEATURES:
            previous = '# CONFIG_'+feature+' is not set'
            if previous not in contents:
                raise RuntimeError('Unexpected BusyBox config for '+feature)
            contents = contents.replace(previous, 'CONFIG_'+feature+'=y')
        config.write_text(contents)
        make('oldconfig')
        make('CC='+str(cc), 'EXTRA_CFLAGS=-Os -std=gnu11 -mno-red-zone -fno-stack-protector '
             '-fno-pie -ffunction-sections -fdata-sections',
             'EXTRA_LDFLAGS=-static -no-pie -Wl,--build-id=none,--gc-sections', 'busybox')
        names = re.findall(r'^#define APPLET_NO_(\w+) \d+$',
                           (src/'include/applet_tables.h').read_text(), re.M)
        if names != list(COMMANDS):
            raise RuntimeError(f'Unexpected applet list: {names}')
        candidate = output.with_suffix('.tmp')
        shutil.copy2(src/'busybox', candidate)
        candidate.replace(output)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--offline', action='store_true')
    parser.add_argument('--cache', type=Path, default=Path(os.environ.get(
        'KYRO_DISTFILES', Path.home()/'.cache/kyroos/distfiles')))
    parser.add_argument('--jobs', type=int, default=min(4, os.cpu_count() or 1))
    args = parser.parse_args()
    base = ROOT/'build/ports'
    sdk = base/'mesa/sdk'
    sources = (base/'mesa/sources.mk').read_text()
    musl = base/'mesa'/re.search(r'^MUSL := (\S+)$', sources, re.M).group(1)
    output = base/'busybox-text'
    args.cache.mkdir(parents=True, exist_ok=True)
    archive = source_archive(args.cache.resolve(), VERSION+'.tar.bz2', SHA256, MIRRORS, args.offline)
    with (base/'textutils.lock').open('a') as lock:
        fcntl.flock(lock, fcntl.LOCK_EX)
        inputs = [Path(__file__), sdk/'lib/libc.a', sdk/'lib/crt1.o', musl/'tools/musl-gcc.specs.sh']
        keys = [SHA256, *[digest(path) for path in inputs], str((sdk/'ready').stat().st_mtime_ns)]
        stamp = base/'textutils.build'
        key = hashlib.sha256('\n'.join(keys).encode()).hexdigest()
        if not (output.exists() and stamp.exists() and stamp.read_text().strip() == key):
            log_file = base/'textutils-build.log'
            print(f'Building BusyBox text utilities ({log_file})', flush=True)
            with log_file.open('w') as log:
                try:
                    build(archive, sdk, musl, output, args.jobs, log)
                except subprocess.CalledProcessError:
                    print('\n'.join(log_file.read_text(errors='replace').splitlines()[-24:]),
                          file=sys.stderr)
                    raise
            stamp.write_text(key+'\n')
        directory = ROOT/'build/isodir/bin'
        directory.mkdir(parents=True, exist_ok=True)
        for command in COMMANDS:
            shutil.copy2(output, directory/command)
        print('Staged BusyBox '+', '.join(COMMANDS), flush=True)


if __name__ == '__main__':
    main()
