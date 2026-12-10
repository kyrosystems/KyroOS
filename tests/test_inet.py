#!/usr/bin/env python3
"""Compare the actual KyroOS address converters to host network byte order."""
import ctypes as c
import errno
from pathlib import Path
import random
import socket
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
with tempfile.TemporaryDirectory() as work:
    tmp = Path(work)
    (tmp/'errno.c').write_text('int kyro_errno;\n')
    subprocess.run(['cc','-shared','-fPIC','-O2','-Wall','-Wextra','-Werror','-ffreestanding',
                    '-Derrno=kyro_errno','-Dinet_pton=kyro_pton','-Dinet_ntop=kyro_ntop',
                    '-Iuserspace/lib/libc','-Isrc/include','-Ilimine',
                    'userspace/lib/libc/inet.c',tmp/'errno.c','-o',tmp/'inet.so'],
                   check=True,cwd=ROOT)
    lib = c.CDLL(str(tmp/'inet.so'))
    pton, ntop = lib.kyro_pton, lib.kyro_ntop
    pton.argtypes = [c.c_int,c.c_char_p,c.c_void_p]
    ntop.argtypes = [c.c_int,c.c_void_p,c.c_void_p,c.c_uint32]
    ntop.restype = c.c_void_p
    error = c.c_int.in_dll(lib,'kyro_errno')
    rng = random.Random(6)
    for af, host, width, extra in [
        (2,socket.AF_INET,4,['127.0.0.1','0.0.0.0','255.255.255.255']),
        (10,socket.AF_INET6,16,['::','::1','::ffff:192.0.2.1','2001:DB8:0:1::1',
                              '1::2:0:0:3:4','1:2:3:4:5:6:7::','fe80::100:20'])]:
        raw = c.create_string_buffer(16)
        text = c.create_string_buffer(46)
        cases = extra + [socket.inet_ntop(host,rng.randbytes(width)) for _ in range(512)]
        for addr in cases:
            expected = socket.inet_pton(host,addr)
            assert pton(af,addr.encode(),raw)==1 and raw.raw[:width]==expected, addr
            assert ntop(af,raw,text,len(text))==c.addressof(text)
            assert socket.inet_pton(host,text.value.decode())==expected
            assert pton(af,text.value,raw)==1 and raw.raw[:width]==expected
            assert not ntop(af,raw,text,len(text.value)) and error.value==errno.ENOSPC
        for bad in (b'',b'1:2',b'::1::2',b'::ffff:1.2.3.256',b'1:2:3:4:5:6:7:8:9',
                    b'fe80::1%lo',b'127.1',b'01.2.3.4',b'0x7f.0.0.1',b'1.2.3.4 '):
            before=raw.raw
            assert pton(af,bad,raw)==0 and raw.raw==before, bad
    assert pton(999,b'::1',raw)==-1 and error.value==errno.EAFNOSUPPORT
    assert not ntop(999,raw,text,len(text)) and error.value==errno.EAFNOSUPPORT
    print('PASS inet_pton/inet_ntop, 1034 IPv4/IPv6 round trips and failure paths')
