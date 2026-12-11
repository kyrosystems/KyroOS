#!/usr/bin/env python3
"""Check BusyBox applet dispatch, byte ranges, POSIX regex and named control bytes."""
import argparse
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

PORT = Path(__file__).resolve().parent
ROOT = PORT.parents[1]
sys.path.insert(0, str(ROOT/'tests'))
from test_installer_preflight import guest


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--kvm', action='store_true')
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix='kyro-text-test-') as name:
        work = Path(name)
        tree = work/'iso'
        shutil.copytree(ROOT/'build/isodir', tree)
        shutil.copyfile(PORT/'guest-test.sh', tree/'etc/textcheck')
        config = tree/'boot/limine/limine.conf'
        entries = set(config.read_text().splitlines())
        with config.open('a') as boot:
            for path in ('/bin/awk', '/bin/tr', '/bin/od', '/bin/sed', '/etc/textcheck'):
                line = '    module_path: boot():'+path
                if line not in entries:
                    print(line, file=boot)
        iso = work/'test.iso'
        subprocess.run(['xorriso', '-as', 'mkisofs', '-quiet', '-R', '-J', '-iso-level', '3',
                        '-b', 'boot/limine/limine-bios-cd.bin', '-no-emul-boot', '-boot-load-size',
                        '4', '-boot-info-table', '-o', iso, tree], check=True)
        disk = work/'private.raw'
        with disk.open('xb') as f:
            f.truncate(4 << 20)
        guest(disk, iso, args.kvm, [('user', 'user@kyroos'), ('bash /etc/textcheck', 'TEXTUTILS-GUEST-OK')])
        print('PASS native sed, awk, od -a/-t a, tr ranges, classes, deletion and squeeze')


if __name__ == '__main__':
    main()
