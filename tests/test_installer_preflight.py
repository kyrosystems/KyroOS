#!/usr/bin/env python3
"""Exercise the real KyroOS installer in QEMU using only private ISO trees and new raw files."""
import argparse
import hashlib
from pathlib import Path
import shutil
import struct
import subprocess
import tempfile
import time

ROOT = Path(__file__).resolve().parents[1]
MIB = 1024 * 1024
INSTALL = 'installer --yes --test-accounts'
ALIASES = ('abcdefghi', 'abcdefghi2', 'abcdef~1', 'abcdef~2')


def make_iso(tmp, fixtures):
    tree = tmp / 'iso'
    shutil.copytree(ROOT / 'build/isodir', tree)
    with (tree / 'boot/limine/limine.conf').open('a') as config:
        for name, length in fixtures.items():
            with (tree / 'bin' / name).open('xb') as f:
                f.truncate(length)
            print(f'    module_path: boot():/bin/{name}', file=config)
    iso = tmp / 'test.iso'
    subprocess.run(['xorriso', '-as', 'mkisofs', '-quiet', '-R', '-J', '-iso-level', '3',
                    '-b', 'boot/limine/limine-bios-cd.bin', '-no-emul-boot', '-boot-load-size', '4',
                    '-boot-info-table', '-o', iso, tree], check=True)
    return iso


def guest(disk, iso, kvm, commands):
    log = disk.with_suffix('.log')
    log.write_bytes(b'')
    cmd = ['qemu-system-x86_64', '-m', '512M', '-display', 'none', '-nic', 'none', '-no-reboot',
           '-device', 'virtio-rng-pci,disable-modern=on,disable-legacy=off',
           '-drive', f'file={disk},format=raw,if=ide,index=0',
           '-monitor', 'stdio', '-serial', f'file:{log}']
    if iso:
        cmd += ['-cdrom', iso, '-boot', 'order=d']
    if kvm:
        cmd += ['-accel', 'kvm', '-cpu', 'host']
    vm = subprocess.Popen(cmd, stdin=subprocess.PIPE, stdout=subprocess.DEVNULL)
    try:
        def read():
            return log.read_text(errors='replace')

        def wait(marker, offset):
            deadline = time.monotonic() + 100
            while vm.poll() is None and time.monotonic() < deadline:
                if marker in read()[offset:]:
                    return
                time.sleep(.1)
            raise AssertionError(f'Missing {marker!r}\n{read()[-1900:]}')

        wait('kyroos login:', 0)
        keys = {' ': 'spc', '-': 'minus', '/': 'slash'}
        for line, marker in commands:
            start = len(read())
            for key in [*line, 'ret']:
                vm.stdin.write(f'sendkey {keys.get(key, key)} 35\n'.encode())
                vm.stdin.flush()
                time.sleep(.08)
            wait(marker, start)
        return read()
    finally:
        if vm.poll() is None:
            vm.terminate()
        vm.wait(timeout=10)


def inspect_fat(disk):
    data = disk.read_bytes()

    def u32(pos):
        return struct.unpack_from('<I', data, pos)[0]

    boot = u32(446 + 8) * 512
    fat = boot + struct.unpack_from('<H', data, boot + 14)[0] * 512
    size = u32(boot + 36) * 512
    base = fat + 2 * size
    end = u32(462 + 8) * 512
    assert data[fat:fat+size] == data[fat+size:base]
    assert data[boot+512:boot+1024] == data[boot+3584:boot+4096]
    if shutil.which('fsck.fat'):
        partition = disk.with_suffix('.fat')
        partition.write_bytes(data[boot:end])
        subprocess.run(['fsck.fat', '-n', partition], check=True)
    seen = set()

    def chain(cluster):
        buf = bytearray()
        while cluster < 0x0ffffff8:
            assert 2 <= cluster < 2 + (end - base) // 512 and cluster not in seen
            seen.add(cluster)
            pos = base + (cluster - 2) * 512
            buf += data[pos:pos+512]
            cluster = u32(fat + cluster * 4)
        return buf

    files, aliases = {}, {}

    def visit(path, cluster):
        directory = chain(cluster)
        parts, sums, used = [], [], set()
        for i in range(0, len(directory), 32):
            slot = directory[i:i+32]
            if not slot[0]:
                break
            if slot[0] == ord('.'):
                continue
            if slot[11] == 8:
                assert not path and slot[:11] == data[boot+71:boot+82]
                continue
            if slot[11] == 15:
                parts.insert(0, slot[1:11] + slot[14:26] + slot[28:32])
                sums.append(slot[13])
                continue
            alias = bytes(slot[:11])
            assert alias not in used
            used.add(alias)
            check = 0
            for b in alias:
                check = (((check & 1) << 7) + (check >> 1) + b) & 255
            assert sums and all(n == check for n in sums)
            name = b''.join(parts).decode('utf-16le').split('\0')[0]
            key = path + '/' + name
            aliases[key] = alias
            parts, sums = [], []
            child = int.from_bytes(slot[20:22], 'little') << 16
            child |= int.from_bytes(slot[26:28], 'little')
            if slot[11] & 16:
                visit(key, child)
            else:
                length = int.from_bytes(slot[28:32], 'little')
                content = chain(child)
                assert len(content) == (length + 511) // 512 * 512
                assert not any(content[length:])
                files[key] = content[:length]
        assert not parts

    visit('', 2)
    assert u32(boot + 512 + 488) == (end - base) // 512 - len(seen)
    assert u32(boot + 512 + 492) == len(seen) + 2
    assert seen == set(range(2, len(seen) + 2))
    assert aliases['/bin/abcdef~1'] == b'ABCDEF~1   '
    assert aliases['/bin/abcdef~2'] == b'ABCDEF~2   '
    assert {aliases['/bin/' + f] for f in ALIASES[:2]} == {b'ABCDEF~3   ', b'ABCDEF~4   '}
    assert files['/limine.conf'] == files['/boot/limine/limine.conf']
    assert b'guest:x:1000:1000:Kyro User:/home/guest:/bin/sh\n' in files['/etc/passwd']
    assert b'guest:x:1000:\n' in files['/etc/group']
    assert b'guest::' in files['/etc/shadow']


def check(kvm, fixtures, error):
    with tempfile.TemporaryDirectory(prefix='kyro-preflight-') as name:
        tmp = Path(name)
        disk = tmp / 'guest.raw'
        with disk.open('xb') as f:
            f.truncate(48 * MIB)
            for offset in (0, MIB, 40 * MIB):
                f.seek(offset)
                f.write(b'keep this sector')
        original = hashlib.sha256(disk.read_bytes()).digest()
        iso = make_iso(tmp, fixtures)
        commands = [('root', 'KyroOS Tmux')]
        if error:
            commands.append((INSTALL, 'FAT preflight failed. Disk untouched.'))
            log = guest(disk, iso, kvm, commands)
            assert error in log, log[-1200:]
            assert hashlib.sha256(disk.read_bytes()).digest() == original
            print('PASS unchanged disk on', error, flush=True)
        else:
            commands += [(INSTALL + ' --user root', 'invalid or reserved user name'),
                         (INSTALL + ' --user guest', 'installed successfully!')]
            guest(disk, iso, kvm, commands)
            inspect_fat(disk)
            guest(disk, None, kvm, [('guest', 'KyroOS Tmux'), ('pwd', '/home/guest')])
            print('PASS FAT chains, aliases, checksums, accounts and cold login', flush=True)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--kvm', action='store_true')
    args = parser.parse_args()
    check(args.kvm, dict.fromkeys(ALIASES, 513), None)
    check(args.kvm, {'bad?name': 1}, 'invalid FAT name')
    check(args.kvm, {'casefold': 1, 'CASEFOLD': 1}, 'duplicate FAT name')
    check(args.kvm, {f'very-long-directory-slot-test-{i}': 1 for i in range(90)}, 'FAT directory full')
    check(args.kvm, {'oversized': 33 * MIB}, 'FAT partition full')
