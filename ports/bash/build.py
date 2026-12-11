#!/usr/bin/env python3
"""Build a static GNU Bash for KyroOS using a private single-threaded musl port."""
from concurrent.futures import ThreadPoolExecutor
import argparse
import fcntl
import hashlib
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
from urllib.request import urlopen

PORT = Path(__file__).resolve().parent
ROOT = PORT.parents[1]
CACHE = ROOT/'build/ports'
GNU = 'https://ftp.gnu.org/gnu/bash/'
MIRROR = 'https://mirrors.kernel.org/gnu/bash/'
INPUTS = ['build.py','start.inc','prepare-musl.py','syscalls.c','sources.sha256']


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def sources(name):
    if name.startswith('musl'):
        return ['https://musl.libc.org/releases/'+name,
                'https://distfiles.alpinelinux.org/distfiles/v3.21/'+name]
    name = 'bash-5.3-patches/'+name if name.startswith('bash53-') else name
    return [GNU+name,MIRROR+name]


def fetch(record, folder, offline):
    sha, name = record.split()
    dest = folder/name
    if dest.exists() and digest(dest) == sha:
        return
    if offline:
        raise ValueError(f'Missing or invalid cached {dest} (expected {sha})')
    errors = []
    for url in sources(name):
        try:
            with tempfile.TemporaryDirectory(dir=folder,prefix='.bash-download-') as name:
                tmp = Path(name)/dest.name
                with urlopen(url, timeout=15) as response, tmp.open('xb') as f:
                    shutil.copyfileobj(response,f)
                if digest(tmp) != sha:
                    raise ValueError('SHA-256 mismatch')
                tmp.replace(dest)
            return
        except (OSError,ValueError) as e:
            errors.append(f'{url}: {e}')
    raise RuntimeError('\n'.join(errors))


def fingerprint():
    h = hashlib.sha256()
    for path in [*(PORT/f for f in INPUTS), ROOT/'src/include/sysnum.h']:
        h.update(path.read_bytes())
    for args in (['gcc','-dumpfullversion'],['gcc','-dumpmachine'],['ld','--version']):
        h.update(subprocess.check_output(args))
    return h.hexdigest()


def build(work, source, jobs, log):
    env = dict(os.environ, LC_ALL='C', TZ='UTC', SOURCE_DATE_EPOCH='1753891200',
               MAKEFLAGS='', CC='gcc', CFLAGS='-O2 -mno-red-zone -fno-stack-protector')
    for var in ('CPPFLAGS','LDFLAGS','LIBS','CONFIG_SITE','CPATH','C_INCLUDE_PATH',
                'LIBRARY_PATH','GCC_EXEC_PREFIX','CFLAGS_FOR_BUILD'):
        env.pop(var,None)

    def run(*cmd, cwd=work, data=None):
        subprocess.run(cmd,cwd=cwd,env=env,stdin=data,stdout=log,stderr=subprocess.STDOUT,check=True)

    for name in ('musl-1.2.5','bash-5.3'):
        run('tar','-xzf',source/(name+'.tar.gz'))
    musl = work/'musl-1.2.5'
    bash = work/'bash-5.3'
    prefix = work/'sysroot'
    run('python3',PORT/'prepare-musl.py',musl)
    run('./configure','--prefix='+str(prefix),'--disable-shared',cwd=musl)
    run('make',f'-j{jobs}',cwd=musl)
    run('make','install',cwd=musl)
    for i in range(1,21):
        with (source/f'bash53-{i:03d}').open('rb') as patch:
            run('patch','--batch','-p0',cwd=bash,data=patch)
    config_sub = bash/'support/config.sub'
    before = config_sub.read_text()
    if before.count('| fiwix*') != 1:
        raise ValueError('unsupported upstream config.sub')
    config_sub.write_text(before.replace('| fiwix*','| kyroos* | fiwix*'))
    env.update(CC=str(prefix/'bin/musl-gcc'), CC_FOR_BUILD='gcc',
               CFLAGS='-Os -mno-red-zone -fno-stack-protector -fno-pie',
               LDFLAGS='-static -no-pie -Wl,--build-id=none',
               ac_cv_func_select='yes', ac_cv_func_pselect='no', bash_cv_dev_fd='standard',
               bash_cv_getcwd_malloc='yes', bash_cv_getenv_redef='yes',
               bash_cv_func_sigsetjmp='present', bash_cv_getcwd_calls_popen='no')
    build_host = subprocess.check_output(['sh',bash/'support/config.guess'],text=True).strip()
    run('./configure','--host=x86_64-unknown-kyroos','--build='+build_host,
        '--without-bash-malloc','--enable-readline','--disable-job-control',
        '--enable-process-substitution','--disable-nls','--disable-net-redirections',cwd=bash)
    run('make',f'-j{jobs}','bash',cwd=bash)
    run('strip','--strip-all',bash/'bash')
    headers = subprocess.check_output(['readelf','-lW',bash/'bash'],text=True)
    asm = subprocess.check_output(['objdump','-d',bash/'bash'],text=True)
    if any(s in headers for s in ('INTERP','DYNAMIC',' RWE ',' TLS ')) or any(
            l.rstrip().endswith(('\tsyscall','\tsysenter')) or '%fs:0x' in l for l in asm.splitlines()):
        raise ValueError('unexpected runtime dependency or Linux syscall in Bash ELF')
    return bash/'bash'


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--output',type=Path,default=CACHE/'bash')
    parser.add_argument('--offline',action='store_true',default=os.getenv('KYRO_BASH_OFFLINE')=='1')
    parser.add_argument('--jobs',type=int,default=min(8,os.cpu_count() or 1))
    args = parser.parse_args()
    CACHE.mkdir(parents=True,exist_ok=True)
    source = Path(os.environ.get('KYRO_DISTFILES',Path.home()/'.cache/kyroos/distfiles')).resolve()
    source.mkdir(parents=True,exist_ok=True)
    state = CACHE/'bash.build'
    binary = CACHE/'bash'
    key = fingerprint()
    with (CACHE/'bash.lock').open('a') as lock:
        fcntl.flock(lock,fcntl.LOCK_EX)
        if not (state.exists() and binary.exists() and state.read_text().split()==[key,digest(binary)]):
            records = (PORT/'sources.sha256').read_text().splitlines()
            with ThreadPoolExecutor(max_workers=4) as pool:
                list(pool.map(lambda row: fetch(row,source,args.offline),records))
            logfile = CACHE/'bash-build.log'
            print(f'Building GNU Bash 5.3.20. Log at {logfile}',flush=True)
            with tempfile.TemporaryDirectory(prefix='kyro-bash-') as name, logfile.open('w') as log:
                # The GNU build tools pass unquoted paths internally. Keep the
                # temporary build and compiler prefix on a space-free path.
                if any(c.isspace() for c in name):
                    raise ValueError('use a space-free TMPDIR for the upstream GNU build')
                result = build(Path(name),source,max(1,args.jobs),log)
                stage = CACHE/'bash.new'
                shutil.copy2(result,stage)
                stage.replace(binary)
                state.write_text(key+' '+digest(binary)+'\n')
        dest = args.output.resolve()
        if dest != binary and (not dest.exists() or digest(dest)!=digest(binary)):
            dest.parent.mkdir(parents=True,exist_ok=True)
            tmp = dest.with_name(dest.name+'.new')
            shutil.copy2(binary,tmp)
            tmp.replace(dest)


if __name__ == '__main__':
    main()
