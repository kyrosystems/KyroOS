/* Offscreen Gallium test. Positions are clip-space, the color is interpolated
 * by real TGSI vertex and fragment shaders. The two samples also check BGRA
 * channel order, the framebuffer's clear value, and coverage outside the tri. */
#include "pipe/p_context.h"
#include "pipe/p_screen.h"
#include "pipe/p_shader_tokens.h"
#include "pipe/p_state.h"
#include "cso_cache/cso_context.h"
#include "util/u_draw_quad.h"
#include "util/u_inlines.h"
#include "util/u_simple_shaders.h"
#include "softpipe/sp_public.h"
#include "null/null_sw_winsys.h"
#include <stdio.h>

enum { WIDTH = 64, HEIGHT = 64 };

static const float vertices[3][2][4] = {
    {{-0.8f, -0.8f, 0, 1}, {1, 0, 0, 1}},
    {{ 0.8f, -0.8f, 0, 1}, {0, 1, 0, 1}},
    {{ 0.0f,  0.8f, 0, 1}, {0, 0, 1, 1}}
};

int main(void)
{
    struct sw_winsys *winsys = null_sw_create();
    struct pipe_screen *screen = winsys ? softpipe_create_screen(winsys) : NULL;
    struct pipe_context *pipe = screen ? screen->context_create(screen, NULL) : NULL;
    struct cso_context *cso = pipe ? cso_create_context(pipe) : NULL;
    if (!cso) return 1;

    struct pipe_resource image = {
        .target = PIPE_TEXTURE_2D, .format = PIPE_FORMAT_B8G8R8A8_UNORM,
        .width0 = WIDTH, .height0 = HEIGHT, .depth0 = 1, .array_size = 1,
        .bind = PIPE_BIND_RENDER_TARGET
    };
    struct pipe_resource *target = screen->resource_create(screen, &image);
    struct pipe_surface view = {.format = image.format};
    struct pipe_surface *surface = target ? pipe->create_surface(pipe, target, &view) : NULL;
    struct pipe_resource *buffer = pipe_buffer_create(screen, PIPE_BIND_VERTEX_BUFFER,
                                                      PIPE_USAGE_DEFAULT, sizeof(vertices));
    if (!surface || !buffer) return 1;
    pipe_buffer_write(pipe, buffer, 0, sizeof(vertices), vertices);

    struct pipe_framebuffer_state fb = {.width=WIDTH, .height=HEIGHT, .nr_cbufs=1, .cbufs={surface}};
    struct pipe_blend_state blend = {.rt={{.colormask=PIPE_MASK_RGBA}}};
    struct pipe_depth_stencil_alpha_state depth = {0};
    struct pipe_rasterizer_state raster = {.half_pixel_center=1, .bottom_edge_rule=1, .depth_clip=1};
    struct pipe_viewport_state viewport = {.scale={32,32,1}, .translate={32,32,0}};
    struct pipe_vertex_element layout[2] = {
        {.src_offset=0, .src_format=PIPE_FORMAT_R32G32B32A32_FLOAT},
        {.src_offset=16, .src_format=PIPE_FORMAT_R32G32B32A32_FLOAT}
    };
    const unsigned semantics[] = {TGSI_SEMANTIC_POSITION,TGSI_SEMANTIC_COLOR};
    const unsigned indexes[] = {0,0};
    void *vs = util_make_vertex_passthrough_shader(pipe, 2, semantics, indexes, FALSE);
    void *fs = util_make_fragment_passthrough_shader(pipe, TGSI_SEMANTIC_COLOR,
                                                     TGSI_INTERPOLATE_PERSPECTIVE, TRUE);
    if (!vs || !fs) return 1;
    cso_set_framebuffer(cso, &fb);
    union pipe_color_union clear = {.f={0,0,0,1}};
    pipe->clear(pipe, PIPE_CLEAR_COLOR, &clear, 1, 0);
    cso_set_blend(cso, &blend);
    cso_set_depth_stencil_alpha(cso, &depth);
    cso_set_rasterizer(cso, &raster);
    cso_set_viewport(cso, &viewport);
    cso_set_vertex_elements(cso, 2, layout);
    cso_set_vertex_shader_handle(cso, vs);
    cso_set_fragment_shader_handle(cso, fs);
    util_draw_vertex_buffer(pipe, cso, buffer, 0, 0, PIPE_PRIM_TRIANGLES, 3, 2);
    pipe->flush(pipe, NULL, 0);

    struct pipe_transfer *transfer;
    const unsigned char *map = pipe_transfer_map(pipe, target, 0, 0, PIPE_TRANSFER_READ,
                                                  0, 0, WIDTH, HEIGHT, &transfer);
    if (!map) return 1;
    const unsigned char *center = map + (HEIGHT/2)*transfer->stride + (WIDTH/2)*4;
    int pass = !map[0] && !map[1] && !map[2] && map[3] == 255 &&
               center[0] >= 128 && center[0] <= 132 &&
               center[1] >= 62 && center[1] <= 68 && center[2] >= 58 && center[2] <= 65 &&
               center[3] == 255;
    printf("Gallium %s BGRA %u %u %u %u\n", screen->get_name(screen),
           center[0], center[1], center[2], center[3]);
    pipe->transfer_unmap(pipe, transfer);
    cso_destroy_context(cso);
    pipe->delete_vs_state(pipe, vs);
    pipe->delete_fs_state(pipe, fs);
    pipe_surface_reference(&surface, NULL);
    pipe_resource_reference(&target, NULL);
    pipe_resource_reference(&buffer, NULL);
    pipe->destroy(pipe);
    screen->destroy(screen);
    puts(pass ? "GALLIUMCHECK: PASS" : "GALLIUMCHECK: FAIL");
    return !pass;
}
