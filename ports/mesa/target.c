/* Offscreen software target for the KyroOS immediate-mode GL frontend. */
#include "softpipe_target.h"
#include "gl_vertex.h"
#include "pipe/p_context.h"
#include "pipe/p_screen.h"
#include "pipe/p_state.h"
#include "pipe/p_shader_tokens.h"
#include "util/u_inlines.h"
#include "util/u_draw_quad.h"
#include "util/u_simple_shaders.h"
#include "cso_cache/cso_context.h"
#include "softpipe/sp_public.h"
#include "null/null_sw_winsys.h"
#include "state_tracker/sw_winsys.h"
#include <GL/gl.h>
#include <stdlib.h>

enum { CAPACITY = 768 };
struct input { float position[4], color[4]; };
static struct {
    struct pipe_screen *screen;
    struct pipe_context *pipe;
    struct cso_context *cso;
    struct pipe_resource *color, *depth, *vertices;
    struct pipe_framebuffer_state fb;
    void *vs, *fs;
    struct input batch[CAPACITY];
    unsigned count, mode;
    bool ztest, cull, dirty;
} state;

static void submit(void)
{
    if (!state.count) return;
    struct pipe_depth_stencil_alpha_state depth = {0};
    depth.depth.enabled = state.ztest;
    depth.depth.writemask = state.ztest;
    depth.depth.func = PIPE_FUNC_LESS;
    cso_set_depth_stencil_alpha(state.cso, &depth);
    struct pipe_rasterizer_state raster = {
        .cull_face = state.cull ? PIPE_FACE_BACK : PIPE_FACE_NONE,
        .half_pixel_center = 1, .bottom_edge_rule = 1, .depth_clip = 1
    };
    cso_set_rasterizer(state.cso, &raster);
    pipe_buffer_write(state.pipe, state.vertices, 0,
                      state.count*sizeof(state.batch[0]), state.batch);
    util_draw_vertex_buffer(state.pipe, state.cso, state.vertices, 0, 0,
                            state.mode, state.count, 2);
    state.count = 0;
    state.dirty = true;
}

static struct pipe_resource *attachment(unsigned w, unsigned h, enum pipe_format format,
                                        unsigned bind, struct pipe_surface **surface)
{
    struct pipe_resource desc = {.target=PIPE_TEXTURE_2D, .format=format,
        .width0=w, .height0=h, .depth0=1, .array_size=1, .bind=bind};
    struct pipe_resource *image = state.screen->resource_create(state.screen, &desc);
    struct pipe_surface view = {.format=format};
    if (image) *surface = state.pipe->create_surface(state.pipe, image, &view);
    return image;
}

void sp_target_destroy(void)
{
    if (state.cso) cso_destroy_context(state.cso);
    if (state.vs) state.pipe->delete_vs_state(state.pipe, state.vs);
    if (state.fs) state.pipe->delete_fs_state(state.pipe, state.fs);
    pipe_surface_reference(&state.fb.cbufs[0], NULL);
    pipe_surface_reference(&state.fb.zsbuf, NULL);
    pipe_resource_reference(&state.color, NULL);
    pipe_resource_reference(&state.depth, NULL);
    pipe_resource_reference(&state.vertices, NULL);
    if (state.pipe) state.pipe->destroy(state.pipe);
    if (state.screen) state.screen->destroy(state.screen);
    memset(&state, 0, sizeof(state));
}

int sp_target_init(unsigned width, unsigned height)
{
    sp_target_destroy();
    struct sw_winsys *winsys = null_sw_create();
    state.screen = winsys ? softpipe_create_screen(winsys) : NULL;
    if (!state.screen) {
        if (winsys) winsys->destroy(winsys);
        return -1;
    }
    state.pipe = state.screen->context_create(state.screen, NULL);
    if (!state.pipe || !(state.cso = cso_create_context(state.pipe))) goto fail;
    state.fb.width = width;
    state.fb.height = height;
    state.fb.nr_cbufs = 1;
    state.color = attachment(width, height, PIPE_FORMAT_B8G8R8A8_UNORM,
                             PIPE_BIND_RENDER_TARGET, &state.fb.cbufs[0]);
    state.depth = attachment(width, height, PIPE_FORMAT_Z32_FLOAT,
                             PIPE_BIND_DEPTH_STENCIL, &state.fb.zsbuf);
    state.vertices = pipe_buffer_create(state.screen, PIPE_BIND_VERTEX_BUFFER, PIPE_USAGE_STREAM,
                                        sizeof(state.batch));
    if (!state.fb.cbufs[0] || !state.fb.zsbuf || !state.vertices) goto fail;
    const unsigned sem[] = {TGSI_SEMANTIC_POSITION,TGSI_SEMANTIC_COLOR}, idx[] = {0,0};
    state.vs = util_make_vertex_passthrough_shader(state.pipe, 2, sem, idx, FALSE);
    state.fs = util_make_fragment_passthrough_shader(state.pipe, TGSI_SEMANTIC_COLOR,
                                                      TGSI_INTERPOLATE_PERSPECTIVE, TRUE);
    if (!state.vs || !state.fs) goto fail;
    cso_set_vertex_shader_handle(state.cso, state.vs);
    cso_set_fragment_shader_handle(state.cso, state.fs);
    cso_set_framebuffer(state.cso, &state.fb);
    struct pipe_blend_state blend = {.rt={{.colormask=PIPE_MASK_RGBA}}};
    cso_set_blend(state.cso, &blend);
    struct pipe_vertex_element layout[2] = {
        {.src_offset=0,.src_format=PIPE_FORMAT_R32G32B32A32_FLOAT},
        {.src_offset=sizeof(float)*4,.src_format=PIPE_FORMAT_R32G32B32A32_FLOAT}
    };
    cso_set_vertex_elements(state.cso, 2, layout);
    sp_target_viewport(0, 0, width, height);
    return 0;
fail:
    sp_target_destroy();
    return -1;
}

void sp_target_viewport(int x, int y, int width, int height)
{
    submit();
    struct pipe_viewport_state vp = {.scale={width*.5f, height*-.5f, .5f},
                                     .translate={x+width*.5f, y+height*.5f, .5f}};
    cso_set_viewport(state.cso, &vp);
}

void sp_target_clear(unsigned mask, uint32_t color, uint32_t depth)
{
    submit();
    unsigned clear = 0;
    if (mask & GL_COLOR_BUFFER_BIT) clear |= PIPE_CLEAR_COLOR;
    if (mask & GL_DEPTH_BUFFER_BIT) clear |= PIPE_CLEAR_DEPTH;
    union pipe_color_union rgba = {.f={((color>>16)&255)/255.f, ((color>>8)&255)/255.f,
                                       (color&255)/255.f, (color>>24)/255.f}};
    state.pipe->clear(state.pipe, clear, &rgba, depth/(double)UINT32_MAX, 0);
    state.dirty |= !!(clear & PIPE_CLEAR_COLOR);
}

static void primitive(unsigned mode, const gl_vertex_t **v, unsigned count)
{
    bool depth = glIsEnabled(GL_DEPTH_TEST), cull = glIsEnabled(GL_CULL_FACE);
    if (state.mode != mode || state.ztest != depth || state.cull != cull ||
        state.count + count > CAPACITY) submit();
    state.mode = mode;
    state.ztest = depth;
    state.cull = cull;
    for (unsigned i = 0; i < count; ++i) {
        state.batch[state.count++] = (struct input){{v[i]->x,v[i]->y,v[i]->z,v[i]->w},
                                                      {v[i]->r,v[i]->g,v[i]->b,v[i]->a}};
    }
}

void gl_rasterize_triangle(const gl_vertex_t *a, const gl_vertex_t *b, const gl_vertex_t *c)
{
    const gl_vertex_t *v[] = {a,b,c};
    primitive(PIPE_PRIM_TRIANGLES, v, 3);
}

void gl_rasterize_line(const gl_vertex_t *a, const gl_vertex_t *b)
{
    const gl_vertex_t *v[] = {a,b};
    primitive(PIPE_PRIM_LINES, v, 2);
}

void sp_target_readback(uint32_t *buffer, unsigned pitch)
{
    submit();
    if (!state.dirty) return;
    state.pipe->flush(state.pipe, NULL, 0);
    struct pipe_transfer *transfer;
    const uint8_t *map = pipe_transfer_map(state.pipe, state.color, 0, 0, PIPE_TRANSFER_READ,
                                           0, 0, state.fb.width, state.fb.height, &transfer);
    if (!map) abort();
    for (unsigned y = 0; y < state.fb.height; ++y)
        memcpy((uint8_t *)buffer + (size_t)y*pitch, map + (size_t)y*transfer->stride,
               state.fb.width*sizeof(*buffer));
    state.pipe->transfer_unmap(state.pipe, transfer);
    state.dirty = false;
}
