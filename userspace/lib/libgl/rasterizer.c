#include "GL/gl.h"
#include <kyrovk.h>
#include <kyroos_gfx.h>
#include <stdint.h>
#include <stdbool.h>

typedef struct {
    float x, y, z, w;
    float r, g, b, a;
    float u, v;
    float nx, ny, nz;
    float sx, sy, sz;
} gl_vertex_t;

static VkVertex3D project(const gl_vertex_t *v) {
    uint32_t color = 0xff000000u | ((uint32_t)(v->r*255)&255)<<16 |
                     ((uint32_t)(v->g*255)&255)<<8 | ((uint32_t)(v->b*255)&255);
    return (VkVertex3D){v->sx,v->sy,v->sz,color};
}

void gl_rasterize_triangle(const gl_vertex_t *v0, const gl_vertex_t *v1, const gl_vertex_t *v2) {
    VkVertex3D a = project(v0), b = project(v1), c = project(v2);
    float area = (c.x-a.x)*(b.y-a.y) - (c.y-a.y)*(b.x-a.x);
    if (area == 0 || (area < 0 && glIsEnabled(GL_CULL_FACE))) return;
    kyrovk_triangle(&a,area > 0 ? &b : &c,area > 0 ? &c : &b,
                    glIsEnabled(GL_DEPTH_TEST) ? gl_get_depth_buffer() : NULL,true);
}

void gl_rasterize_line(const gl_vertex_t *v0, const gl_vertex_t *v1) {
    int x0 = (int)v0->sx, y0 = (int)v0->sy;
    int x1 = (int)v1->sx, y1 = (int)v1->sy;

    gfx_draw_line(x0,y0,x1,y1,project(v0).color);
}
