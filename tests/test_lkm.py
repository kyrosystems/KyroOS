#!/usr/bin/env python3
"""Build a disposable BIOS image from the existing ISO tree. Run modules only inside QEMU."""
import argparse
from pathlib import Path
import shutil
import struct
import subprocess
import tempfile
import time

ROOT = Path(__file__).resolve().parents[1]
FIXTURE = r'''
#include "lkm.h"
#include "log.h"
#ifndef DETACHED
LKM_REQUIRES("hello");
// Simulate a driver which drains its last request between detach attempts.
static int can_unload(void) {
    static int drained;
    return drained++;
}
LKM_CAN_UNLOAD(can_unload);
#endif
static int start(void) {
#ifdef DETACHED
    klog(LOG_INFO,"LKM_TEST_BAD_INIT");
#elif defined(FAIL)
    return 17;
#else
    klog(LOG_INFO,"LKM_TEST_START");
#endif
    return 0;
}
static void stop(void) { klog(LOG_INFO,"LKM_TEST_STOP"); }
LKM_INIT(start);
LKM_EXIT(stop);
'''


def prepare(tmp):
    tree = tmp/'iso'
    shutil.copytree(ROOT/'build/isodir', tree)
    modules = tree/'lib/modules'
    src = tmp/'probe.c'
    src.write_text(FIXTURE)
    cc = ['gcc','-std=c11','-ffreestanding','-fPIC','-O2','-fno-stack-protector',
          '-mno-red-zone','-mgeneral-regs-only','-I',ROOT/'src/include','-c',src]
    subprocess.run([*cc,'-o',modules/'consumer.ko'], check=True)
    subprocess.run([*cc,'-DFAIL','-o',modules/'failed.ko'], check=True)
    probe = tmp/'probe.ko'
    subprocess.run([*cc,'-DDETACHED','-o',probe], check=True)
    tag = tmp/'abi'
    subprocess.run(['objcopy','--dump-section',f'.kyro.abi={tag}',probe],check=True)
    magic, version = struct.unpack('<II', tag.read_bytes())
    tag.write_bytes(struct.pack('<II', magic, version+1))
    subprocess.run(['objcopy','--update-section',f'.kyro.abi={tag}',probe,modules/'wrong.ko'],check=True)
    subprocess.run(['objcopy','--remove-section','.kyro.abi',probe,modules/'untagged.ko'],check=True)
    tag.write_bytes(b'bad')
    subprocess.run(['objcopy','--update-section',f'.kyro.abi={tag}',probe,modules/'short.ko'],check=True)
    with (tree/'boot/limine/limine.conf').open('a') as f:
        for name in ('consumer','failed','wrong','untagged','short'):
            print(f'    module_path: boot():/lib/modules/{name}.ko',file=f)
    image = tmp/'test.iso'
    subprocess.run(['xorriso','-as','mkisofs','-quiet','-R','-J','-iso-level','3',
                    '-b','boot/limine/limine-bios-cd.bin','-no-emul-boot','-boot-load-size','4',
                    '-boot-info-table','-o',image,tree],check=True)
    return image, version


def check(tmp, kvm):
    image, version = prepare(tmp)
    log = tmp/'serial.log'
    cmd = ['qemu-system-x86_64','-m','256M','-display','none','-nic','none','-no-reboot',
           '-cdrom',image,'-monitor','stdio','-serial',f'file:{log}']
    if kvm:
        cmd += ['-accel','kvm','-cpu','host']
    vm = subprocess.Popen(cmd,stdin=subprocess.PIPE,stdout=subprocess.DEVNULL)
    try:
        def read():
            return log.read_text(errors='replace') if log.exists() else ''

        def wait(marker, offset=0, timeout=12):
            deadline = time.monotonic()+timeout
            while vm.poll() is None and time.monotonic() < deadline:
                if marker in read()[offset:]:
                    return
                time.sleep(.1)
            raise RuntimeError(f'Missing {marker!r}\n{read()[-1700:]}')

        def enter(line, marker):
            start = len(read())
            for key in [*line,'ret']:
                key = 'spc' if key == ' ' else key
                vm.stdin.write(f'sendkey {key} 35\n'.encode())
                vm.stdin.flush()
                time.sleep(.08)
            wait(marker,start)

        wait('kyroos login:', timeout=45)
        enter('root','KyroOS Tmux')
        enter('insmod wrong','LKM: incompatible module ABI')
        enter('insmod untagged','LKM: missing .kyro.abi')
        enter('insmod short','insmod: failed to load module')
        enter('insmod consumer',"required module 'hello' is not loaded")
        assert 'LKM_TEST_START' not in read()
        enter('insmod hello','Hello from the example')
        enter('insmod failed','Module init failed with code 17')
        enter('lsmod',f'abi:{version}  refs:1')
        enter('insmod consumer','LKM_TEST_START')
        enter('lsmod',f'abi:{version}  refs:2')
        enter('rmmod hello','rmmod: module or loader busy')
        assert 'Goodbye from the example' not in read()
        enter('rmmod consumer',"Module 'consumer' refused detach")
        assert 'LKM_TEST_STOP' not in read()
        enter('lsmod',f'abi:{version}  refs:2')
        enter('rmmod consumer','LKM_TEST_STOP')
        enter('rmmod hello','Goodbye from the example')
        enter('lsmod','(no modules loaded)')
        text = read()
        assert 'LKM_TEST_BAD_INIT' not in text and text.count('LKM_TEST_START') == 1
        assert not any(key in text for key in ('PANIC:', 'EMERGENCY EXCEPTION', '[Userspace crash]'))
        print(f'PASS LKM ABI {version}, malformed and missing tags, init rollback, busy unload and release')
    finally:
        vm.terminate()
        try:
            vm.wait(timeout=5)
        except subprocess.TimeoutExpired:
            vm.kill()
            vm.wait()


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--kvm',action='store_true')
    with tempfile.TemporaryDirectory(prefix='kyro-lkm-') as work:
        check(Path(work), parser.parse_args().kvm)
