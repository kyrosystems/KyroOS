#!/usr/bin/env python3
"""Build a freestanding KyroOS application without staging it in the live image."""
import argparse
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
USER = ROOT/'userspace'


def run(*command):
    subprocess.run(command, cwd=USER, check=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('inputs',type=Path,nargs='+',help='C, C++, Rust, NASM, relocatable ELF or static archive')
    parser.add_argument('-o','--output',type=Path,required=True)
    parser.add_argument('-I',dest='includes',type=Path,action='append',default=[])
    args = parser.parse_args()
    output = args.output.resolve()
    inputs = [p.resolve(strict=True) for p in args.inputs]
    if output in inputs:
        parser.error('output would overwrite an input')
    output.parent.mkdir(exist_ok=True,parents=True)
    run('make','-s','libs')
    names = subprocess.check_output(['make','-s','sdk-objects'],cwd=USER,text=True).split()
    flags = ['-O2','-ffreestanding','-fno-pie','-fno-pic','-fno-stack-protector',
             '-ffunction-sections','-fdata-sections','-mno-red-zone','-Wall','-Wextra']
    flags += ['-I'+str(p.resolve()) for p in args.includes]
    flags += ['-I'+p for p in ('lib/libc','lib/kyroos_gfx','lib/libgl','lib/libvulkan',
                                'lib/libtls','lib/tui','lib','../src/include','../limine')]
    with tempfile.TemporaryDirectory(dir=output.parent) as tmp:
        temp = Path(tmp)
        crt = temp/'crt0.o'
        run('nasm','-f','elf64','crt0.asm','-o',crt)
        objects = []
        for i,src in enumerate(inputs):
            obj = temp/f'obj{i}.o'
            if src.suffix == '.c':
                run('gcc','-std=c11',*flags,'-c',src,'-o',obj)
            elif src.suffix in ('.cc','.cpp','.cxx'):
                run('g++','-std=c++17','-fno-exceptions','-fno-rtti','-fno-threadsafe-statics',
                    '-fno-use-cxa-atexit',*flags,'-c',src,'-o',obj)
            elif src.suffix == '.asm':
                run('nasm','-f','elf64',src,'-o',obj)
            elif src.suffix == '.rs':
                run('rustc','--edition=2021','--crate-type=lib','--emit=obj','-Cpanic=abort',
                    '-Cno-redzone=yes','-Crelocation-model=static','-Copt-level=2',src,'-o',obj)
            elif src.suffix in ('.o','.a'):
                obj = src
            else:
                parser.error(f'unsupported input {src}')
            objects.append(obj)
        result = temp/'program'
        run('ld','-m','elf_x86_64','-nostdlib','--gc-sections','-T','linker.ld','-o',result,crt,
            '--start-group',*objects,*names,'--end-group')
        headers = subprocess.check_output(['readelf','-lW',result],text=True)
        if 'INTERP' in headers or 'DYNAMIC' in headers or ' RWE ' in headers or ' TLS ' in headers:
            parser.error('unsupported runtime segment in output')
        result.replace(output)
    print(output)


if __name__ == '__main__':
    main()
