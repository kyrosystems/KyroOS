#ifndef KYRO_GL_VERTEX_H
#define KYRO_GL_VERTEX_H
typedef struct {
    float x, y, z, w;
    float r, g, b, a;
    float u, v;
    float nx, ny, nz;
    float sx, sy, sz;
} gl_vertex_t;
#endif
