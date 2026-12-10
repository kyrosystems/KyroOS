#!/usr/bin/env python3
"""Exercise the actual Vulkan renderer, including untrusted wire inputs."""
import mmap
from pathlib import Path
import struct
import sys
import time

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tools/kyrovk'))
from run import bridge

FRAME = 8 + 140
DRAWS = FRAME + 28
VERTICES = DRAWS + 4096 * 8
PIXELS = VERTICES + 131072 * 16


def submit(mem, expected=2):
    struct.pack_into('<I', mem, 4, 1)
    end = time.monotonic() + 3
    while time.monotonic() < end:
        state, = struct.unpack_from('<I', mem, 4)
        if state != 1:
            assert state == expected, (state, expected)
            return
        time.sleep(.001)
    raise TimeoutError('no GPU completion')


def check(mem):
    assert struct.unpack_from('<I', mem, 8)[0] in (1, 2)
    for w, h in ((64, 32), (129, 83)):
        struct.pack_into('<5I', mem, FRAME, w, h, 0xff102030, 7, 2)
        struct.pack_into('<4I', mem, DRAWS, 0, 6, 2, 1)
        for k, (z, color) in enumerate(((.2, 0xffe02010), (.6, 0xff00cc00))):
            for i, (x, y) in enumerate(((0, 0), (w, 0), (0, h))):
                struct.pack_into('<3fI', mem, VERTICES + (k*3+i)*16, x, y, z, color)
        struct.pack_into('<3fI', mem, VERTICES+96, 3.5, 3.5, 0, 0xff0022ff)
        submit(mem)
        def pixel(x, y):
            return struct.unpack_from('<I', mem, PIXELS+(y*w+x)*4)[0]
        assert pixel(w-1, h-1) == 0xff102030
        assert pixel(2, 2) == 0xffe02010
        assert pixel(3, 3) == 0xff0022ff
    # Split the two depth-tested triangles without changing their order.
    struct.pack_into('<I', mem, FRAME+16, 3)
    struct.pack_into('<6I', mem, DRAWS, 0, 3, 0, 3, 2, 1)
    original = mem[PIXELS:PIXELS+w*h*4]
    submit(mem)
    assert mem[PIXELS:PIXELS+w*h*4] == original
    struct.pack_into('<I', mem, FRAME+16, 2)
    struct.pack_into('<4I', mem, DRAWS, 0, 6, 2, 1)
    for offset, bad in [(FRAME, 0), (FRAME+4, 2161), (FRAME+12, 131073),
                        (FRAME+16, 4097), (DRAWS, 5), (DRAWS+4, 8),
                        (DRAWS+4, 4), (VERTICES, 0x7fc00000)]:
        old = mem[offset:offset+4]
        struct.pack_into('<I', mem, offset, bad)
        submit(mem, 3)
        mem[offset:offset+4] = old
    submit(mem)
    struct.pack_into('<7I',mem,FRAME,64,32,0,3,1,0x010001,0x000101)
    struct.pack_into('<2I',mem,DRAWS,4,3)
    for i,(x,y) in enumerate(((0,0),(128,0),(0,64))):
        struct.pack_into('<3fI',mem,VERTICES+16*i,x,y,0,0xfffcfcfc)
    submit(mem)
    assert struct.unpack_from('<I',mem,PIXELS+(7*64+3)*4)[0] == 0xffff0306
    print('PASS hardware Vulkan, depth, colors, points, resize and invalid input recovery')


if __name__ == '__main__':
    with bridge() as args:
        path = args[1].split('mem-path=')[1].split(',id=')[0].replace(',,', ',')
        with open(path, 'r+b') as f, mmap.mmap(f.fileno(), 0) as mem:
            check(mem)
