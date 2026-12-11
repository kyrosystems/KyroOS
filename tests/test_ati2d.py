#!/usr/bin/env python3
"""Compare the guest console on ATI Rage 128 and Radeon RV100 MMIO and the CPU framebuffer."""
import argparse
from pathlib import Path
import subprocess
import tempfile
import time

ROOT = Path(__file__).resolve().parents[1]
VERIFIED = ': native 2D fill and copy verified on scanout'


def capture(iso, work, model, kvm):
    work.mkdir()
    log = work/'serial.log'
    cmd = ['qemu-system-x86_64', '-cdrom', iso, '-m', '256M', '-display', 'none',
           '-vga', 'none', '-device', f'ati-vga,model={model}' if model else 'VGA',
           '-nic', 'none', '-serial', f'file:{log}', '-monitor', 'stdio', '-no-reboot']
    if kvm:
        cmd.extend(['-accel', 'kvm', '-cpu', 'host'])
    vm = subprocess.Popen(cmd, stdin=subprocess.PIPE, stdout=subprocess.DEVNULL)

    def monitor(command):
        vm.stdin.write((command+'\n').encode())
        vm.stdin.flush()

    def wait(marker, offset=0):
        deadline = time.monotonic() + 60
        while time.monotonic() < deadline and vm.poll() is None:
            if log.exists() and marker in log.read_text(errors='replace')[offset:]:
                return
            time.sleep(.1)
        raise RuntimeError(f'missing {marker!r}: {log.read_text(errors="replace")[-500:]}')

    def enter(command, marker):
        offset = len(log.read_text(errors='replace'))
        keys = {'/':'slash', ' ':'spc', '.':'dot'}
        for key in [*command, 'ret']:
            monitor('sendkey '+keys.get(key,key)+' 25')
            time.sleep(.055)
        wait(marker, offset)

    def screen(name):
        shot = work/(name+'.ppm')
        monitor('screendump '+str(shot))
        for _ in range(100):
            if shot.exists():
                data = shot.read_bytes()
                if data.startswith(b'P6\n') and data.count(b'\n',0,40) >= 3:
                    _, size, _, pixels = data.split(b'\n',3)
                    w,h = map(int,size.split())
                    if len(pixels) == w*h*3:
                        # Exclude the blinking cursor on the prompt line by
                        # capturing the middle of the console for both scenes.
                        return w,h,pixels[(h//4)*w*3:(3*h//4)*w*3]
            time.sleep(.05)
        raise RuntimeError('screendump did not finish')

    try:
        wait('kyroos login:')
        enter('user', 'user@kyroos')
        if model:
            wait(('RV100' if model == 'rv100' else 'Rage128') + VERIFIED)
        else:
            assert VERIFIED not in log.read_text()
        enter('gpuinfo', 'Console driver: '+('ATI native 2D' if model else 'Bochs VBE'))
        enter('clear', 'user@kyroos')
        blank = screen('clear')
        enter('cat /etc/flowcheck.sh', 'user@kyroos')
        text = screen('scroll')
        assert blank != text and len(set(text[2])) > 1
        return blank,text
    finally:
        vm.terminate()
        vm.wait(timeout=10)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--iso', type=Path)
    parser.add_argument('--kvm', action='store_true')
    args = parser.parse_args()
    iso = args.iso or max(ROOT.glob('KyroOS-*.iso'), key=lambda p:p.stat().st_mtime)
    with tempfile.TemporaryDirectory() as tmp:
        cpu = capture(iso, Path(tmp)/'cpu', None, args.kvm)
        for model in ('rv100', 'rage128p'):
            gpu = capture(iso, Path(tmp)/model, model, args.kvm)
            assert cpu == gpu, f'{model}: console clear or scrolling differs from CPU'
    print('PASS RV100 and Rage 128 engine readback, cleared and scrolled console matched CPU output')
