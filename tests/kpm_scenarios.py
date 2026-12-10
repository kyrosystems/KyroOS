"""Network scenarios for the console smoke test's private HTTP server."""
import gzip
import hashlib
from pathlib import Path
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]


def exercise_packages(blobs, url, enter, wait_log):
    from kpm_repo import catalog
    source = ROOT/'ports/gunzip'
    program = ROOT/'build/ports/gunzip'
    subprocess.run([sys.executable, ROOT/'tools/kyrocc.py', source/'main.c', source/'gzip.c',
                    source/'puff.c', '-I',source/'compat', '-o',program], check=True)
    blobs['/gunzip'] = program.read_bytes()
    blobs['/gzip'] = gzip.compress(b'KPM-GZIP-',mtime=0) + gzip.compress(b'OK\n',mtime=0)
    blobs['/corrupt'] = blobs['/gzip'][:-1]
    script = (ROOT/'etc/shellcheck.sh').read_bytes()

    def entry(name, deps='', src='/etc/shellcheck.sh', payload=script):
        manifest = (f'id={name}\nversion=1.0\ntype=bin\nsource={src}\n'
                    f'sha256={hashlib.sha256(payload).hexdigest()}\n')
        if deps:
            manifest += f'depends={deps}\n'
        return manifest.encode()

    blobs['/packages'] = catalog([
        entry('cyca','cycb'), entry('cycb','cyca'), entry('missing','unavailable'),
        entry('rollback'), entry('badroot','netdemo,rollback',payload=b'wrong hash'),
        entry('gunzip',src=url+'/gunzip',payload=blobs['/gunzip']),
        entry('left','gunzip'), entry('right','gunzip'), entry('bundle','left,right,netdemo'),
    ])
    digest = hashlib.sha256(blobs['/packages']).hexdigest()
    enter(f'kpm update {url}/packages {digest}')
    wait_log('kpm: indexed bundle',25)
    enter('kpm install cyca')
    wait_log('kpm: dependency cycle at cyca',6)
    enter('kpm install missing')
    wait_log('kpm: no valid manifest for unavailable',6)
    enter('kpm install badroot')
    wait_log('kpm: installed rollback',6)
    wait_log('kpm: removed rollback',6)
    enter('kpm verify netdemo')
    wait_log('kpm: verified netdemo',6,2)
    enter('kpm install bundle')
    wait_log('kpm: installed gunzip',25)
    wait_log('kpm: installed bundle',10)
    enter('kpm remove gunzip')
    wait_log('kpm: gunzip is required by ',6)
    enter(f'wget --output-document /tmp/t.gz {url}/gzip')
    wait_log("wget: Saved '/tmp/t.gz'",15)
    enter('gunzip -t /tmp/t.gz')
    wait_log('gunzip: OK (12 bytes)',8)
    enter('gunzip /tmp/t.gz /tmp/expanded')
    enter('cat /tmp/expanded')
    wait_log('KPM-GZIP-OK',6)
    enter('gunzip /tmp/t.gz /tmp/expanded')
    wait_log('gunzip: cannot create output',6)
    enter(f'wget --output-document /tmp/bad.gz {url}/corrupt')
    wait_log("wget: Saved '/tmp/bad.gz'",15)
    enter('gunzip -t /tmp/bad.gz')
    wait_log('gunzip: corrupt or oversized stream',6)
    for name in ('bundle','left','right','gunzip'):
        enter('kpm remove '+name)
        wait_log('kpm: removed '+name,6)
    print('PASS KPM dependencies, cycle detection, rollback, protected removal and gunzip',flush=True)

    def publish(*items):
        blobs['/m'] = catalog(items)
        digest = hashlib.sha256(blobs['/m']).hexdigest()
        enter(f'kpm update {url}/m {digest}')

    # A bad refresh cannot change the prior generation. A good one retires
    # only this source, leaving both installed files and other URLs intact.
    publish(entry('freshonly'),entry('freshonly'))
    wait_log('kpm: invalid catalog or manifest',25,2)
    enter('kpm show netsecond')
    wait_log('netsecond 1.0 [bin]',8)
    publish(entry('freshonly'),entry('kyro-demo'))
    wait_log('kpm: indexed freshonly',25)
    wait_log('kpm: retired 2 catalog entries',8)
    enter('kpm show netsecond')
    wait_log('kpm: no valid manifest for netsecond',8)
    enter('kpm verify netdemo')
    wait_log('kpm: verified netdemo',8,3)
    enter('kpm show bundle')
    wait_log('Depends: left,right,netdemo',8)
    publish(entry('freshonly'))
    wait_log('kpm: retired 1 catalog entries',25)
    enter('kpm show kyro-demo')
    wait_log('kpm: no valid manifest for kyro-demo',8)
    enter('kpm search fresh')
    wait_log('freshonly 1.0 [bin]',8)
    print('PASS KPM generation replacement, invalid update, scoped retirement and boot fallback suppression',flush=True)
