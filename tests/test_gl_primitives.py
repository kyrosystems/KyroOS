#!/usr/bin/env python3
"""Check GL primitive order at batch boundaries and past the old 2048-vertex cap."""
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
# Record the vertex IDs passed from the real GL front end to the rasterizer.
HARNESS = """
#include "gl.c"
extern int dprintf(int fd, const char *format, ...);

void gl_rasterize_triangle(const gl_vertex_t *a, const gl_vertex_t *b, const gl_vertex_t *c) {
    dprintf(1, "%d %d %d\\n", (int)a->x, (int)b->x, (int)c->x);
}

void gl_rasterize_line(const gl_vertex_t *a, const gl_vertex_t *b) {
    dprintf(1, "%d %d\\n", (int)a->x, (int)b->x);
}

int main(int argc, char **argv) {
    if (argc != 3) return 1;
    int count = atoi(argv[2]);
    for (int pass = 0; pass < 2; pass++) {
        glBegin(atoi(argv[1]));
        for (int i = 0; i < count; i++) glVertex3f(i, 0, 0);
        glEnd();
    }
    return 0;
}
"""


def expected(mode, count):
    if mode == 1:  # GL_LINES
        return [(i, i+1) for i in range(0, count-1, 2)]
    if mode == 4:  # GL_TRIANGLES
        return [(i, i+1, i+2) for i in range(0, count-2, 3)]
    result = []
    step = 4 if mode == 7 else 2
    for i in range(0, count-3, step):
        # GL_QUAD_STRIP orders a quad as the first pair and the reversed second pair.
        a, b, c, d = (i, i+1, i+2, i+3) if mode == 7 else (i, i+1, i+3, i+2)
        result.extend(((a, b, c), (a, c, d)))
    return result


with tempfile.TemporaryDirectory() as work:
    src, exe = Path(work)/'check.c', Path(work)/'check'
    src.write_text(HARNESS)
    subprocess.run(['cc', '-std=c11', '-O2', '-ffreestanding', '-ffunction-sections',
                    '-fdata-sections', '-Wl,--gc-sections', '-Wall', '-Wextra', '-Werror',
                    '-Iuserspace/lib/libgl', '-Iuserspace/lib/libvulkan', '-Iuserspace/lib/libc',
                    '-Iuserspace/lib/kyroos_gfx', '-Isrc/include', '-Ilimine', src,
                    '-o', exe, '-lm'], check=True, cwd=ROOT)
    for mode in (1, 4, 7, 8):
        for count in (0, 1, 2, 3, 4, 95, 96, 97, 98, 99, 4099):
            lines = subprocess.check_output([exe, str(mode), str(count)], text=True).splitlines()
            assert [tuple(map(int, line.split())) for line in lines] == expected(mode, count)*2, (
                mode, count)
    print('PASS GL lines, triangles, quads and quad strips across 44 stream cases')
