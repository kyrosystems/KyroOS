#!/usr/bin/env python3
"""Compare the KyroOS gzip decoder with independently generated archives."""
import ctypes as c
import gzip
from pathlib import Path
import struct
import subprocess
import tempfile
import zlib

SRC = Path(__file__).resolve().parents[1] / 'ports/gunzip'


def run():
    with tempfile.TemporaryDirectory() as work:
        lib = Path(work)/'gzip.so'
        subprocess.run(['cc','-shared','-fPIC','-O2','-Wall','-Wextra','-Werror',
                        '-I',SRC/'compat',SRC/'gzip.c',SRC/'puff.c','-o',lib],check=True)
        decode = c.CDLL(str(lib)).gzip_decode
        decode.argtypes = [c.c_void_p,c.c_size_t,c.c_void_p,c.c_size_t,c.POINTER(c.c_size_t)]
        decode.restype = c.c_int

        def check(data, expected=None, capacity=4096):
            buf = c.create_string_buffer(capacity+4)
            buf[capacity:] = b'END!'
            size = c.c_size_t(12345)
            result = decode(data,len(data),buf,capacity,c.byref(size))
            if expected is None:
                assert result and size.value == 12345
            else:
                assert result == 0 and size.value == len(expected)
                assert buf.raw[:size.value] == expected
            assert buf.raw[capacity:] == b'END!'

        text = b'\x00hello\xff' * 500
        compressed = gzip.compress(text,mtime=0)
        check(compressed,text,len(text))
        check(compressed,capacity=len(text)-1)
        check(gzip.compress(b''),b'',0)
        check(gzip.compress(text,compresslevel=0),text)
        check(gzip.compress(text[:10])+gzip.compress(text[10:]),text)
        check(gzip.compress(text)+gzip.compress(text),capacity=len(text)+1)
        check(compressed + b'garbage')
        check(compressed[:-8] + bytes(8))
        check(compressed[:-4] + bytes(4))
        header = compressed[:3]+b'\x1e'+compressed[4:10]+b'\x03\x00tag../evil\0comment\0'
        crc = struct.pack('<H',zlib.crc32(header)&0xffff)
        joined = header + crc + compressed[10:]
        check(joined,text)
        check(header+b'xx'+compressed[10:])
        for i in range(len(joined)):
            check(joined[:i])
        for offset in (0,1,2,3,10,len(joined)-8,len(joined)-4):
            bad = bytearray(joined)
            bad[offset] ^= 0x80
            check(bytes(bad))
        print('PASS gunzip header options, concatenated streams, CRC, size and output bounds')


if __name__ == '__main__':
    run()
