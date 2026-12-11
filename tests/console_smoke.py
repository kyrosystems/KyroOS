#!/usr/bin/env python3
"""Boot/login/console smoke test using QMP (Windows and Linux)."""
import argparse
import os
import hashlib
import http.server
import threading
import tempfile
import json
import re
import shutil
import struct
import statistics
import zlib
import socket
import subprocess
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent


def frame_summary(trace, expected):
    samples = [(int(start), int(end)) for start, end in
               re.findall(r'^KYROVK_FRAME (\d+) (\d+)$', trace.read_text(), re.M)]
    assert len(samples) == expected, (len(samples), expected, trace)
    intervals = [b[1]-a[1] for a,b in zip(samples,samples[1:])]
    render = [end-start for start,end in samples]
    def metrics(values):
        assert min(values) > 0
        return {'samples': len(values), 'median_ms': statistics.median(values)/1e6,
                'p95_ms': sorted(values)[(len(values)*95+99)//100-1]/1e6}
    return {'completion_interval': metrics(intervals), 'host_render': metrics(render)}


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--qemu', default=shutil.which('qemu-system-x86_64') or r'C:\Program Files\qemu\qemu-system-x86_64.exe')
    ap.add_argument('--iso', type=Path)
    ap.add_argument('--tls-clock',action='store_true',help='Check rejection of real HTTPS with a pre-validity RTC')
    ap.add_argument('--no-rng',action='store_true',help='Test clean rejection without entropy')
    ap.add_argument('--gallium', action='store_true', help='Check Mesa softpipe, readback and animated gears')
    ap.add_argument('--gpu',action='store_true',help='Require hardware Vulkan and completed guest GPU frames')
    ap.add_argument('--kvm',action='store_true',help='Use KVM instead of TCG')
    ap.add_argument('--vga', default='std')
    ap.add_argument('--user', choices=['root', 'user'], default='root')
    ap.add_argument('--memory', default='256M')
    ap.add_argument('--trace', action='store_true')
    ap.add_argument('--uefi-code', type=Path)
    ap.add_argument('--uefi-vars', type=Path)
    ap.add_argument('--network',action='store_true',help='Test KPM using a temporary host-only HTTP server')
    ap.add_argument('--persistence',action='store_true',help='Check multiple cold boots and a torn KyroFS checkpoint')
    ap.add_argument('--installer',action='store_true',help='Install to a fresh temporary disk, then cold boot without ISO')
    ap.add_argument('--bench',action='store_true',help='Only run the 24-frame gears benchmark')
    ap.add_argument('--long',action='store_true',help='Benchmark 240 frames')
    ap.add_argument('--stable',action='store_true',help='Use the public GitHub registry from the guest')
    ap.add_argument('--ports',action='store_true',help='Compile, install and run C, C++, Rust and assembly examples')
    args = ap.parse_args()
    if args.gallium and (args.installer or args.persistence or args.stable or args.bench or args.long
                         or args.ports or args.no_rng or args.network or args.gpu or args.tls_clock):
        ap.error('--gallium is a standalone software renderer check')
    if args.tls_clock and (args.installer or args.persistence or args.stable or args.bench or args.long
                           or args.ports or args.no_rng or args.network or args.gpu):
        ap.error('--tls-clock is a standalone test')
    if args.no_rng and (args.persistence or args.installer or args.network or args.stable or args.bench or args.ports):
        ap.error('--no-rng must run alone')
    if args.persistence:
        args.installer=True
    if args.long:
        args.bench = True
    ports = {'c':'C','cpp':'CPP','rs':'RUST','asm':'ASM'}
    if args.ports:
        if args.user != 'root' or args.bench or args.installer or args.stable:
            ap.error('--ports needs a root session without other modes')
        args.network = True
        import sys
        for ext in ports:
            subprocess.run([sys.executable,ROOT/'tools/kyrocc.py',ROOT/f'examples/ports/hello.{ext}',
                            '-o',ROOT/f'build/ports/hello-{ext}'],check=True)
    args.port_markers = ports
    if args.stable and (args.bench or args.installer or args.network or args.user != 'root'):
        ap.error('--stable is a standalone root check')
    if args.bench and args.installer:
        ap.error('choose one mode')
    if args.installer:
        if args.user != 'root':
            ap.error('--installer requires root in the guest')
        with tempfile.TemporaryDirectory(prefix='kyro-install-') as tmp:
            disk = Path(tmp)/'guest.raw'
            with disk.open('xb') as f:
                f.truncate(128*1024*1024)
            run(args, disk, 'install')
            with disk.open('rb') as f:
                mbr = f.read(512)
                assert mbr[510:] == b'\x55\xaa' and mbr[466] == 0x83, 'Invalid partition table'
            if args.persistence:
                run(args, disk, 'seed')
                run(args, disk, 'verify')
                corrupt_latest(disk, mbr)
                run(args, disk, 'recover')
            else:
                run(args, disk, 'cold')
    else:
        run(args)


def corrupt_latest(disk, mbr):
    # Only called with the disposable image created inside TemporaryDirectory.
    start, sectors = struct.unpack_from('<II',mbr,462+8)
    blocks = sectors//8
    bank = min(blocks*3//8, 16384)
    offsets = [start*512+(blocks-2*bank+i*bank)*4096 for i in range(2)]
    with disk.open('r+b') as f:
        generations = []
        for offset in offsets:
            f.seek(offset)
            header = bytearray(f.read(512))
            gen, length, checksum, hdr_crc = struct.unpack_from('<QIII',header,16)
            header[32:36] = bytes(4)
            assert zlib.crc32(header)==hdr_crc and 0<length<bank*4096
            assert zlib.crc32(f.read(length))==checksum
            generations.append(gen)
        assert abs(generations[1]-generations[0])==1
        pos=offsets[generations.index(max(generations))]+512
        f.seek(pos)
        value=f.read(1)[0]
        f.seek(pos)
        f.write(bytes([value^1]))


def run(args, disk=None, phase='live'):
    iso = args.iso or max(ROOT.glob('KyroOS-*.iso'), key=lambda p: p.stat().st_mtime)
    out = ROOT / 'build' / 'test' / 'console' / (args.vga + ('-user' if args.user == 'user' else '') + ('-uefi' if args.uefi_code else ''))
    if args.gallium:
        out = out / 'gallium'
    if args.tls_clock:
        out = out / 'tls-clock'
    if args.no_rng:
        out = out / 'no-rng'
    if args.gpu:
        out = out / 'gpu'
    if args.kvm:
        out = out / 'kvm'
    if args.stable:
        out = out / 'stable'
    if args.bench:
        out = out / ('bench-' + iso.stem)
    if disk:
        out = out / phase
    out.mkdir(parents=True, exist_ok=True)
    log = out / 'serial.log'
    log.write_text('')
    with socket.socket() as probe:
        probe.bind(('127.0.0.1', 0))
        port = probe.getsockname()[1]
    cmd = [args.qemu, '-cdrom', str(iso), '-m', args.memory, '-vga', args.vga,
           '-display', 'none', '-serial', f'file:{log}', '-no-reboot', '-no-shutdown',
           '-qmp', f'tcp:127.0.0.1:{port},server=on,wait=off',
           '-device', 'e1000,netdev=n0', '-netdev', 'user,id=n0']
    if args.tls_clock:
        cmd += ['-rtc','base=2010-01-01T00:00:00']
    if not args.no_rng:
        cmd += ['-device','virtio-rng-pci,disable-modern=on,disable-legacy=off']
    if args.kvm:
        cmd += ['-accel', 'kvm', '-cpu', 'host,-rdrand,-rdseed' if args.no_rng else 'host']
    elif args.no_rng:
        cmd += ['-cpu','qemu64,-rdrand,-rdseed']
    if disk:
        if phase != 'install':
            del cmd[1:3]  # remove -cdrom and ISO, boot from this disk alone
        cmd += ['-drive', f'file={disk},format=raw,if=ide,index=0',
                '-boot', 'order=d' if phase == 'install' else 'order=c']
    if args.uefi_code:
        if not args.uefi_vars:
            ap.error('--uefi-code requires --uefi-vars')
        variables = out / 'uefi-vars.fd'
        shutil.copyfile(args.uefi_vars, variables)
        cmd += ['-drive', f'if=pflash,unit=0,format=raw,readonly=on,file={args.uefi_code}',
                '-drive', f'if=pflash,unit=1,format=raw,file={variables}']
    if args.trace:
        cmd += ['-d', 'int,cpu_reset', '-D', str(out / 'cpu.log')]
    server = None
    if args.gpu:
        import sys
        cmd = [sys.executable,ROOT/'tools/kyrovk/run.py',*cmd[1:]]
    env = {**os.environ, 'QEMU':args.qemu}
    if args.gpu and args.bench:
        trace = out/'renderer.log'
        env['KYROVK_PROFILE_FRAMES'] = '240' if args.long else '24'
        with trace.open('w') as stream:
            proc = subprocess.Popen(cmd, cwd=ROOT, env=env, stderr=stream)
    else:
        proc = subprocess.Popen(cmd, cwd=ROOT, env=env)
    sock = None
    try:
        for _ in range(100):
            try:
                sock = socket.create_connection(('127.0.0.1', port), timeout=2)
                break
            except OSError:
                time.sleep(.1)
        if sock is None:
            raise RuntimeError('QMP unavailable')
        stream = sock.makefile('rwb')
        stream.readline()

        def qmp(command, arguments=None):
            stream.write((json.dumps({'execute': command, 'arguments': arguments or {}}) + '\n').encode())
            stream.flush()
            while True:
                reply = json.loads(stream.readline())
                if 'error' in reply:
                    raise RuntimeError(reply)
                if 'return' in reply:
                    return reply['return']

        def hmp(command):
            return qmp('human-monitor-command', {'command-line': command})

        def wait_log(text, timeout=45, count=1):
            deadline = time.monotonic() + timeout
            while time.monotonic() < deadline:
                if log.exists() and log.read_text(errors='replace').count(text) >= count:
                    return
                if proc.poll() is not None:
                    break
                time.sleep(.2)
            raise RuntimeError(f'Missing serial marker: {text}; see {log}')

        def type_keys(keys):
            for key in keys:
                hmp('sendkey ' + key)
                time.sleep(.09)

        qmp('qmp_capabilities')
        wait_log('SELFTEST_SUMMARY:')
        summary = re.search(r'SELFTEST_SUMMARY: (\d+)/(\d+)', log.read_text(errors='replace'))
        assert summary and int(summary[1]) > 0 and summary[1] == summary[2], 'Boot selftests failed'
        wait_log('kyroos login:')
        if phase=='verify':
            type_keys(list('lockedtest')+['ret'])
            wait_log('Password: ',8)
            type_keys(['ret'])
            wait_log('Login incorrect',8)
            wait_log('kyroos login:',8,2)
            type_keys(list('root')+['ret'])
            wait_log('Password: ',8,2)
            type_keys(list('kyrotest1')+['ret'])  # old password must no longer work
            wait_log('Login incorrect',15,2)
            wait_log('kyroos login:',8,3)
        type_keys(list(args.user) + ['ret'])
        if args.persistence and phase!='install':
            wait_log('Password: ',8,3 if phase=='verify' else 1)
            type_keys(list('kyrotest1' if phase=='seed' else 'updatedtest3')+['ret'])
        wait_log('KyroOS Tmux')
        def enter(command):
            keys = {' ': 'spc', '/': 'slash', '.': 'dot', '-': 'minus', '_': 'shift-minus', ':': 'shift-semicolon'}
            type_keys([keys.get(c, c) for c in command] + ['ret'])
        if args.gallium:
            from gallium_scenarios import exercise
            exercise(enter, wait_log, qmp, out)
            return
        if args.tls_clock:
            wait_log('DHCP: BOUND!')
            enter('wget https://raw.githubusercontent.com/kyrosystems/kpm-stable/index/catalog.kpmidx')
            wait_log('SOCKET: TCP connected.',30)
            wait_log('wget: TLS 1.3 handshake failed.',30)
            assert 'wget: Saved' not in log.read_text(errors='replace')
            print('PASS HTTPS refused before certificate validity')
            return
        if args.no_rng:
            enter('rngcheck')
            wait_log('RNGCHECK: unavailable, TLS rejected',10)
            if args.user == 'root':
                enter('installer --device /dev/sda --yes')
                wait_log('installer: primary IDE disk unavailable, mounted or volatile',8)
                print('PASS installer rejects volatile disk')
            print('PASS no entropy, no TLS keys')
            return
        if phase in ('seed','verify','recover'):
            wait_log('KyroFS: persistent root ready', 5)
            if phase == 'seed':
                enter('installer --yes')
                wait_log('installer: refusing to repartition', 8)
                enter('kpm install kyro-demo')
                wait_log('kpm: installed kyro-demo', 8)
                enter('passwd root')
                wait_log('New password: ',10)
                type_keys(list('updatedtest3')+['ret'])
                wait_log('Retype new password: ',10)
                type_keys(list('updatedtest3')+['ret'])
                wait_log('passwd: password updated for root',15)
                enter('useradd lockedtest')
                wait_log("user 'lockedtest' created", 8)
            else:
                enter('kpm verify kyro-demo')
                wait_log('kpm: verified kyro-demo', 8)
                enter('kyro-demo disk')
                wait_log('SCRIPT: Kyro OS / disk / 1', 8)
            if phase == 'recover':
                wait_log('KyroFS: incomplete checkpoint', 5)
            enter('rootcheck '+phase)
            wait_log('ROOTCHECK PASS '+phase, 12)
            print('PASS installed root '+phase,flush=True)
            return
        if args.gpu:
            wait_log('KyroVK: host Vulkan queue connected', 5)
            enter('gpuinfo')
            wait_log('Renderer      : KyroVK host Vulkan /', 5)
        if args.bench:
            enter('gears --long' if args.long else 'gears --bench')
            wait_log('GEARS_BENCH ', 60)
            expected = (240 if args.long else 24) if args.gpu else 0
            wait_log(f'gpu_frames={expected}',5)
            result = next(line for line in log.read_text(errors='replace').splitlines() if 'GEARS_BENCH ' in line)
            print(result)
            if args.gpu:
                stats = frame_summary(trace, expected)
                stats.update(iso=iso.name, kvm=args.kvm, guest=result)
                print(json.dumps(stats))
                (out/'timings.json').write_text(json.dumps(stats,indent=2)+'\n')
            return
        if args.gpu:
            enter('gpuinfo --check-swap')
            wait_log('GPU swap check passed: retained, discard, CPU fallback', 8)
        if args.stable:
            wait_log('DHCP: BOUND!')
            enter('wget https://github.com/robots.txt')
            wait_log("wget: Saved 'robots.txt' (",65)
            enter('kpm source')
            wait_log('stable https://raw.githubusercontent.com/',5)
            enter('kpm search script')
            wait_log('kyro-script-demo 1.0.0 [bin]',5)
            enter('kpm install gunzip')
            wait_log('kpm: installed gunzip 1.0.0',65)
            enter('kpm verify gunzip')
            wait_log('kpm: verified gunzip',8)
            enter('gunzip --help')
            wait_log('Usage: gunzip -t FILE.gz',8)
            enter('kpm install kyro-script-demo')
            wait_log('kpm: installed kyro-script-demo',65)
            enter('kyro-script-demo demo')
            wait_log('SCRIPT: loop ok',8)
            enter('kpm update')
            wait_log('kpm: indexed kyro-script-demo',65)
            print('PASS github.com HTTPS download, preinstalled stable catalog, installation before update, execution and refresh')
            return
        if phase == 'install':
            enter('installer --device /dev/vda --yes')
            wait_log('installer: unsupported target', 8)
            if args.persistence:
                enter('installer --yes')
                for i, secret in enumerate(('kyrotest1','kyrotest2'),1):
                    wait_log('New password: ',20,i)
                    type_keys(list(secret)+['ret'])
                    wait_log('Retype new password: ',10,i)
                    type_keys(list(secret)+['ret'])
            else:
                enter('installer --yes --test-accounts')
            wait_log('installed successfully!', 100)
            print('PASS installer wrote the temporary guest disk',flush=True)
            return
        if args.user == 'user':
            enter('su root')
            wait_log('su: cannot change credentials, root required',8)
            enter('passwd root')
            wait_log('passwd: only root can update',8)
            enter('installer --yes')
            wait_log('installer: root required',8)
        enter('posixcheck')
        wait_log('POSIXCHECK: PASS', 35)
        enter('rngcheck')
        wait_log('RNGCHECK: secure source ready',10)
        enter('net6check')
        wait_log('NET6CHECK: PASS address conversion and isolated UDP loopback', 8)
        enter('bash /etc/shellcheck.sh demo')
        wait_log('SCRIPT: Kyro OS / demo / 1', 5)
        wait_log('SCRIPT: literal $1', 5)
        wait_log('SCRIPT: loop ok', 5)
        wait_log('SCRIPT: functions ok', 12)
        enter('bash /etc/flowcheck.sh')
        wait_log('FLOW-CHECK-OK', 8)
        enter('kpm search demo')
        wait_log('kyro-demo 1.0.1 [bin]', 5)
        wait_log('kyro-script-demo 1.0.0 [bin]', 5)
        enter('kpm install kyro-demo')
        if args.user == 'root':
            wait_log('kpm: installed kyro-demo 1.0.1 at /usr/local/bin/kyro-demo', 6)
            enter('kyro-demo local')
            wait_log('SCRIPT: Kyro OS / local / 1', 6)
            enter('kpm verify kyro-demo')
            wait_log('kpm: verified kyro-demo', 6)
            enter('kpm upgrade kyro-demo')
            wait_log('kpm: already current', 6)
            enter('kpm remove kyro-demo')
            wait_log('kpm: removed kyro-demo', 6)
        else:
            wait_log('kpm: root required', 6)
        if args.network and args.user == 'root':
            wait_log('DHCP: BOUND!')
            payload = b'#!/bin/sh\necho KPM-HTTP-OK\n'
            blobs = {'/demo':payload}
            class Handler(http.server.BaseHTTPRequestHandler):
                def do_GET(self):
                    if self.path not in blobs:
                        self.send_error(404)
                        return
                    body = blobs[self.path]
                    self.send_response(200)
                    self.send_header('Content-Length',str(len(body)))
                    self.end_headers()
                    self.wfile.write(body)
            server = http.server.ThreadingHTTPServer(('127.0.0.1',0),Handler)
            threading.Thread(target=server.serve_forever,daemon=True).start()
            url = f'http://10.0.2.2:{server.server_port}'
            manifest = (f'id=netdemo\nversion=1.0\ntype=bin\nsource={url}/demo\n'
                        f'sha256={hashlib.sha256(payload).hexdigest()}\n').encode()
            from sys import path
            path.insert(0,str(ROOT / 'tools'))
            from kpm_repo import catalog
            second = manifest.replace(b'id=netdemo',b'id=netsecond')
            invalid = catalog([manifest,manifest])
            blobs['/bad'] = invalid
            enter(f'kpm update {url}/bad {hashlib.sha256(invalid).hexdigest()}')
            wait_log('kpm: invalid catalog or manifest', 25)
            enter('kpm show netdemo')
            wait_log('kpm: no valid manifest for netdemo', 6)
            manifest = catalog([manifest,second])
            blobs['/m'] = manifest
            enter(f'kpm update {url}/m {hashlib.sha256(manifest).hexdigest()}')
            wait_log('kpm: indexed netdemo', 25)
            wait_log('kpm: indexed netsecond', 5)
            blobs['/demo'] = b'bad payload'
            enter('kpm install netdemo')
            wait_log('SHA-256 mismatch', 20)
            blobs['/demo'] = payload
            enter('kpm install netdemo')
            wait_log('kpm: installed netdemo', 20)
            enter('netdemo')
            wait_log('KPM-HTTP-OK', 5)
            from kpm_scenarios import exercise_packages
            exercise_packages(blobs, url, enter, wait_log)
            if args.ports:
                records = []
                for ext in args.port_markers:
                    name = 'hello-'+ext
                    data = (ROOT/'build/ports'/name).read_bytes()
                    blobs['/'+name] = data
                    records.append((f'id={name}\nversion=1.0.0\ntype=bin\nsource={url}/{name}\n'
                                    f'sha256={hashlib.sha256(data).hexdigest()}\n').encode())
                blobs['/ports'] = catalog(records)
                digest = hashlib.sha256(blobs['/ports']).hexdigest()
                enter(f'kpm update {url}/ports {digest}')
                wait_log('kpm: indexed hello-asm', 25)
                for ext,marker in args.port_markers.items():
                    enter('kpm install hello-'+ext)
                    wait_log('kpm: installed hello-'+ext+' ', 20)
                    enter('hello-'+ext)
                    wait_log(f'PORT-{marker}-OK', 8)
                print('PASS guest C, C++, Rust and NASM',flush=True)
        enter('gears --check')
        wait_log('Mesa GLU: projection round trip passed', 6)
        enter('gears')
        wait_log('KyroVK: first GPU frame complete' if args.gpu else 'gears: software GL ready', 8)
        frames = []
        for i in range(2):
            time.sleep(1.7)
            shot = out / f'gears{i}.ppm'
            qmp('screendump', {'filename': str(shot)})
            magic, dims, maxval, pixels = shot.read_bytes().split(b'\n', 3)
            width,height = map(int,dims.split())
            assert magic == b'P6' and maxval == b'255' and len(pixels) == width*height*3
            pixels = pixels[width*3*48:]  # Exclude the timing overlay.
            assert len(set(pixels)) > 20
            frames.append(pixels)
        assert sum(a != b for a,b in zip(*frames)) > 5000, 'gears animation stalled'
        type_keys(['q'])
        wait_log('gears: stopped', 5)
        enter('vkcube')
        wait_log('vkcube: swapchain ready', 8)
        if args.gpu:
            wait_log('KyroVK: first GPU frame complete', 8, 2)
        scenes = []
        for i in range(2):
            time.sleep(1.3)
            shot = out / f'vkcube{i}.ppm'
            qmp('screendump', {'filename': str(shot)})
            _, dims, _, pixels = shot.read_bytes().split(b'\n', 3)
            width,height = map(int,dims.split())
            scenes.append(pixels[width*3*60:width*3*(height-140)])
        assert sum(a != b for a,b in zip(*scenes)) > 5000, 'Vulkan scene stalled'
        type_keys(['q'])
        wait_log('Vulkan demo closed successfully.', 5)
        if args.gpu:
            for index, name in enumerate(('cube3d', '3d', 'gradient_demo', 'game'), 3):
                enter(name)
                wait_log('KyroVK: first GPU frame complete', 8, index)
                time.sleep(.2)
                shot = out / f'{name}.ppm'
                qmp('screendump', {'filename': str(shot)})
                pixels = shot.read_bytes().split(b'\n', 3)[-1]
                assert len(set(pixels)) > 8, f'{name} has no visible scene'
                type_keys(['q'])
                time.sleep(.5)
            assert 'GPU submission failed' not in log.read_text(errors='replace')
            print('PASS six accelerated graphics apps')
        if args.user == 'root':
            enter('insmod hello')
            wait_log('Hello from the example', 5)
            enter('rmmod hello')
            wait_log('Goodbye from the example', 5)
            enter('insmod pci_info')
            wait_log('pci_info: ', 5)
            enter('rmmod pci_info')
            wait_log('pci_info: detached', 5)
        text = log.read_text(errors='replace')
        assert not any(x in text for x in ('EMERGENCY EXCEPTION','PANIC:', '[Userspace crash]', 'POSIXCHECK: FAIL'))
        print(f'PASS {args.user}: boot, POSIX, UDP, shell and GL. Artifacts in {out}')
    finally:
        if server:
            server.shutdown()
            server.server_close()
        if sock:
            sock.close()
        proc.terminate()
        try:
            proc.wait(timeout=5)
        except subprocess.TimeoutExpired:
            proc.kill()
            proc.wait()


if __name__ == '__main__':
    main()
