#!/usr/bin/env python3
"""Build a relocatable static OSMesa/softpipe SDK against KyroOS musl."""
import argparse
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

PORT = Path(__file__).resolve().parent
PROJECTS = (
    ('src/util', ('libmesautil',)),
    ('src/mapi', ('glapi/libglapi',)),
    ('src/glsl', ('libglsl', 'libglcpp', 'libnir')),
    ('src/mesa', ('libmesagallium',)),
    ('src/gallium/auxiliary', ('libgallium',)),
    ('src/gallium/drivers/softpipe', ('libsoftpipe',)),
    ('src/gallium/winsys/sw/null', ('libws_null',)),
    ('src/gallium/state_trackers/osmesa', ('libosmesa',)),
)
CFLAGS = '-O2 -mno-red-zone -fno-stack-protector -fno-pie -ffunction-sections -fdata-sections'
CONFIGURE = ['--host=x86_64-linux-musl', '--build=x86_64-pc-linux-gnu',
             '--enable-static', '--disable-shared', '--disable-dri', '--disable-dri3',
             '--disable-egl', '--disable-glx', '--disable-gbm', '--disable-asm',
             '--disable-shared-glapi', '--disable-gles1', '--disable-gles2', '--disable-xvmc',
             '--disable-vdpau', '--disable-va', '--disable-llvm-shared-libs',
             '--disable-gallium-llvm', '--enable-gallium-osmesa', '--with-gallium-drivers=swrast',
             '--with-dri-drivers=']


def run(args, cwd, env):
    subprocess.run(args, cwd=cwd, env=env, check=True)


def build(work, args):
    sysroot = work/'sysroot'
    mesa, musl = work/'mesa', work/'musl'
    shutil.copytree(args.mesa, mesa)
    shutil.copytree(args.musl, musl, ignore=shutil.ignore_patterns(
        'config.mak', 'obj', 'stage', 'libkyromath.a', 'kyromath.a'))
    env = os.environ.copy()
    # Do not let host packages or a make jobserver whose fds aren't inherited
    # select extra drivers or change configure's static cross-link checks.
    env.update(MAKEFLAGS='', MFLAGS='', PKG_CONFIG_PATH='', PKG_CONFIG_LIBDIR='/nonexistent',
               LC_ALL='C')
    make = ['make', '-s', '-j' + str(args.jobs)]
    run([sys.executable, PORT.parent/'bash/prepare-musl.py', musl], musl, env)
    run(['./configure', '--prefix='+str(sysroot), '--disable-shared',
         'CFLAGS=-O2 -mno-red-zone -fno-stack-protector'], musl, env)
    run([*make, 'install'], musl, env)
    cc, cxx = sysroot/'bin/musl-gcc', work/'cxx'
    shutil.copytree(PORT/'cxx', work/'cxxinc')
    cxx.write_text(f'#!/bin/sh\nexec g++ -specs={sysroot}/lib/musl-gcc.specs '
                   f'-nostdinc++ -I{work}/cxxinc -std=gnu++11 -fno-rtti -fno-exceptions "$@"\n')
    cxx.chmod(0o755)
    flags = CFLAGS+' -D__kyroos__'
    env.update(CC=str(cc), CXX=str(cxx), CFLAGS=flags,
               CXXFLAGS=flags+' -fno-threadsafe-statics', LDFLAGS='-static -no-pie')
    run(['./configure', *CONFIGURE], mesa, env)
    archives = []
    for path, libraries in PROJECTS:
        if path == 'src/mesa':
            run([*make, '-C', path, 'main/git_sha1.h'], mesa, env)
        run([*make, '-C', path, *(name+'.la' for name in libraries)], mesa, env)
        for name in libraries:
            target = Path(name)
            archives.append(mesa/path/target.parent/'.libs'/(target.name+'.a'))
    includes = ['-Iinclude', '-Isrc', '-Isrc/gallium/include', '-Isrc/gallium/drivers',
                '-Isrc/gallium/winsys/sw']
    run([cc, *flags.split(), '-D_GNU_SOURCE', *includes, '-c', PORT/'screen.c',
         '-o', work/'screen.o'], mesa, env)
    run([cxx, *flags.split(), '-c', PORT/'cxx/runtime.cpp', '-o', work/'runtime.o'], mesa, env)

    # Merge complete archives, including public GL entry points that gears does
    # not reference. GNU ar's MRI mode retains members with duplicate basenames.
    script = ['CREATE libOSMesa.a', 'ADDMOD screen.o', 'ADDMOD runtime.o']
    script.extend('ADDLIB '+str(archive) for archive in archives)
    subprocess.run(['ar', '-M'], input='\n'.join([*script, 'SAVE', 'END', '']),
                   text=True, cwd=work, check=True)
    lib = args.out/'lib'
    lib.mkdir(parents=True, exist_ok=True)
    shutil.copytree(sysroot/'include', args.out/'include', dirs_exist_ok=True)
    shutil.copytree(mesa/'include/GL', args.out/'include/GL', dirs_exist_ok=True)
    for name in ['crt1.o', 'crti.o', 'crtn.o', 'libc.a']:
        shutil.copy2(sysroot/'lib'/name, lib/name)
    shutil.copy2(work/'libOSMesa.a', lib/'libOSMesa.a')
    (args.out/'ready').touch()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('mesa', 'musl', 'out'):
        parser.add_argument(name, type=Path)
    parser.add_argument('--jobs', type=int, default=min(8, os.cpu_count() or 1))
    args = parser.parse_args()
    # The release's autotools scripts cannot handle whitespace in build paths.
    with tempfile.TemporaryDirectory(prefix='kyro-mesa-', dir='/tmp') as tmp:
        build(Path(tmp), args)


if __name__ == '__main__':
    main()
