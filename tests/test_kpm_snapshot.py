#!/usr/bin/env python3
"""Exercise the actual guest catalog publisher against a disposable filesystem."""
import hashlib
import os
from pathlib import Path
import subprocess
import sys
import tempfile

ROOT=Path(__file__).resolve().parents[1]
sys.path.insert(0,str(ROOT/'tools'))
from kpm_repo import catalog

with tempfile.TemporaryDirectory() as work:
    tmp=Path(work)
    (tmp/'repo').mkdir()
    (tmp/'cache').mkdir()
    header=(ROOT/'src/include/kpm.h').read_text()
    (tmp/'kpm.h').write_text(header.replace('/etc/kpm/','repo/').replace('/var/cache/kpm/','cache/'))
    (tmp/'kyroolib.h').write_text(r'''
#include <stdint.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/wait.h>
#include <sys/stat.h>
#include <openssl/sha.h>
struct dirent { char name[256]; };
#define readdir(fd,n,entry) (0)
#define kyro_spawn(path,argv,env) (-1)
#define print(s) fputs(s,stdout)
static int sha256(const uint8_t *buf,size_t n,uint8_t *out) { return !SHA256(buf,n,out); }
static int test_rename(const char *from,const char *to) {
    if(getenv("INJECT_RENAME_FAILURE")) return -1;
    return rename(from,to);
}
#define rename test_rename
''')
    (tmp/'test.c').write_text(r'''
#include "fetch.c"
#include "list.c"
int main(int argc, char **argv) {
    if (argc==2) {
        package_t pkg;
        return lookup_package(REPO,argv[1],&pkg);
    }
    uint8_t *raw=NULL;
    int n=load_file("incoming",MAX_PAYLOAD,&raw);
    if (n<0) return 2;
    index_entry_t entries[MAX_INDEX];
    int count=decode_catalog(raw,n,entries);
    return !count || publish(argv[2],raw,entries,count);
}
''')
    exe=tmp/'snapshot'
    subprocess.run(['cc','-std=c11','-O2','-I',tmp,'-I',ROOT/'userspace/kpm',
                    tmp/'test.c','-lcrypto','-o',exe],check=True)
    def run(*args,ok=True,fault=False):
        env=dict(os.environ)
        env.pop('INJECT_RENAME_FAILURE',None)
        if fault:
            env['INJECT_RENAME_FAILURE']='1'
        r=subprocess.run([exe,*args],cwd=tmp,env=env,capture_output=True)
        assert r.returncode==(0 if ok else 1),(args,r.returncode,r.stdout,r.stderr)
    def entry(name):
        return f'id={name}\nversion=1\ntype=bin\nsource=/bin/demo\nsha256={"a"*64}\n'.encode()
    def update(source,ids,**kw):
        (tmp/'incoming').write_bytes(catalog([entry(name) for name in ids]))
        run('update',source,**kw)
    db=tmp/'repo/.catalog'
    seed=tmp/'repo/local.kpm'
    seed.write_bytes(entry('local'))
    run('local')
    update('A',['first','local'])
    update('B',['second'])
    old=db.read_bytes()
    update('A',['third'],ok=False,fault=True)
    assert db.read_bytes()==old and not list((tmp/'cache').iterdir())
    run('first')
    update('A',['third'])
    run('first',ok=False)
    run('local',ok=False)
    assert seed.read_bytes()==entry('local')
    run('second')
    run('third')
    update('B',['third'])
    update('A',['fourth'])
    run('third')
    run('second',ok=False)
    valid=db.read_bytes()
    for broken in (b'', valid[:35], valid[:-1], valid[:-1]+bytes([valid[-1]^1])):
        db.write_bytes(broken)
        run('local',ok=False)
        update('B',['fifth'],ok=False)
        assert db.read_bytes()==broken
    # Valid checksums alone must never authorize malformed or duplicate records.
    for body in (b'X'*33, bytes(32)+b'\xff\xff', valid[36:]*2):
        db.write_bytes(b'KPS1'+hashlib.sha256(body).digest()+body)
        run('local',ok=False)
        update('B',['fifth'],ok=False)
    db.unlink()
    for i in range(4):
        update(str(i),[f'pkg{i}_{n}' for n in range(128)])
    old=db.read_bytes()
    update('overflow',['extra'],ok=False)
    assert db.read_bytes()==old
    update('0',['replacement'])
    run('pkg3_127')
    run('replacement')
    print('PASS KPM interrupted publication, source ownership, withdrawal, corrupt snapshots and capacity')
