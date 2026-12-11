#!/usr/bin/env python3
"""Boot a VirGL-only guest and check native PCI rendering, scanout and an application."""
import argparse
import os
from pathlib import Path
import re
import subprocess
import tempfile
import time


def check(iso, node, kvm, work):
    serial = work / 'serial.log'
    errors = work / 'qemu.log'
    cmd = ['qemu-system-x86_64', '-cdrom', str(iso), '-m', '512M', '-vga', 'none',
           '-device', 'virtio-vga-gl', '-display', f'egl-headless,rendernode={node}',
           '-nic', 'none', '-serial', f'file:{serial}', '-monitor', 'stdio', '-no-reboot']
    if kvm:
        cmd.extend(['-accel', 'kvm', '-cpu', 'host'])
    with errors.open('w') as err:
        vm = subprocess.Popen(cmd, stdin=subprocess.PIPE, stdout=subprocess.DEVNULL, stderr=err)
    def log():
        return serial.read_text(errors='replace') if serial.exists() else ''
    def wait(pattern, offset=0, seconds=60):
        end = time.monotonic() + seconds
        while vm.poll() is None and time.monotonic() < end:
            match = re.search(pattern, log()[offset:])
            if match:
                return match
            time.sleep(.1)
        raise RuntimeError(f'Missing {pattern!r}\n{log()[-2000:]}\n{errors.read_text()[-2000:]}')
    def enter(line):
        offset = len(log())
        for key in [*line, 'ret']:
            code = {' ': 'spc', '-': 'minus'}.get(key, key)
            vm.stdin.write(f'sendkey {code} 25\n'.encode())
            vm.stdin.flush()
            time.sleep(.05)
        return offset

    def image(name):
        shot = work / (name + '.ppm')
        vm.stdin.write(f'screendump "{shot}"\n'.encode())
        vm.stdin.flush()
        for _ in range(100):
            if shot.exists():
                parts = shot.read_bytes().split(b'\n', 3)
                if len(parts) == 4 and parts[0] == b'P6' and parts[2] == b'255':
                    width, height = map(int, parts[1].split())
                    if len(parts[3]) == width * height * 3:
                        return parts[3][48 * width * 3:]  # Exclude timing caption.
            time.sleep(.05)
        raise TimeoutError('Incomplete QEMU screendump')

    try:
        wait(r'triangle readback red=\d+ green=\d+ total=4096 PASS')
        wait('depth and gradient readback PASS')
        if not any(os.path.realpath(fd) == str(node.resolve()) for fd in Path(f'/proc/{vm.pid}/fd').iterdir()):
            raise RuntimeError(f'QEMU did not open {node}')
        wait('kyroos login:')
        wait('user@kyroos', enter('user'))
        wait(r'VirGL \(virtio-gpu PCI\) / host OpenGL', enter('gpuinfo'))
        wait('GPU swap check passed', enter('gpuinfo --check-swap'))
        start = enter('gears --bench')
        wait('gears: VirGL GPU ready', start)
        result = wait(r'GEARS_BENCH [^\r\n]*frames=24 ticks=\d+ fps_x100=\d+ gpu_frames=24\b', start, 120)
        start = enter('gears')
        wait('VirGL: first GPU frame complete', start)
        first = image('gears1')
        time.sleep(.4)
        second = image('gears2')
        assert len(first) == len(second)
        assert sum(a != b for a, b in zip(first, second)) > 5000, 'gears animation stalled'
        colors = [0, 0, 0]
        for r, g, b in zip(second[::3], second[1::3], second[2::3]):
            colors[0] += r > 64 and r > 2 * max(g, b)
            colors[1] += g > 64 and g > 1.5 * max(r, b)
            colors[2] += b > 64 and b > 1.5 * max(r, g)
        assert min(colors) > 400, f'missing colored gears: {colors}'
        print(f'PASS triangle, depth, gradient, swap and animated gears on {node}\n{result.group()}')
    finally:
        vm.terminate()
        try:
            vm.wait(timeout=10)
        except subprocess.TimeoutExpired:
            vm.kill()
            vm.wait()


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--iso', type=Path, required=True)
    parser.add_argument('--rendernode', type=Path, default=Path('/dev/dri/renderD128'))
    parser.add_argument('--kvm', action='store_true')
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as work:
        check(args.iso.resolve(), args.rendernode.resolve(), args.kvm, Path(work))
