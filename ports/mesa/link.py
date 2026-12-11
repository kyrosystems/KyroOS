#!/usr/bin/env python3
"""Link x86-64 objects against a relocatable KyroOS OSMesa SDK."""
from pathlib import Path
import subprocess
import sys


def gcc_file(name):
    return subprocess.check_output(['gcc', '-print-file-name='+name], text=True).strip()


if __name__ == '__main__':
    if len(sys.argv) < 4:
        sys.exit('usage: link.py SDK_DIRECTORY OUTPUT INPUT.o ...')
    sdk, output, *objects = sys.argv[1:]
    lib = Path(sdk)/'lib'
    subprocess.run(['ld', '-m', 'elf_x86_64', '-static', '-nostdlib', '-z', 'noexecstack',
                    '--build-id=none', '--gc-sections', '-s', '-o', output,
                    lib/'crt1.o', lib/'crti.o', gcc_file('crtbeginS.o'), *objects,
                    '--start-group', lib/'libOSMesa.a', lib/'libc.a',
                    gcc_file('libgcc.a'), gcc_file('libgcc_eh.a'), '--end-group',
                    gcc_file('crtendS.o'), lib/'crtn.o'], check=True)
