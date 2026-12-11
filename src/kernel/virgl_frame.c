/* Translate the bounded KyroOS frame ABI into virgl capset 1 commands.
 * Applications supply screen-space vertices and draw counts. Shader text and
 * the virgl command stream are owned by the kernel. */
#include "virtio_gpu.h"
#include "kstring.h"
#include "log.h"
#include "pmm.h"
#include "vmm.h"
#include "uaccess.h"
#include "errno.h"

enum { COLOR_RES = 1, Z_RES, VBO_RES };
enum { COLOR_SURFACE = 1, Z_SURFACE, SOLID_BLEND, POINT_BLEND, NO_DEPTH,
       LESS_DEPTH, RASTER_OP, ELEMENTS, VS, FS, GRADIENT_FS };
enum { BGRA8 = 1, Z16 = 16, RGB32F = 30, R8 = 64 };
enum { BLEND = 1, RASTER, DSA, SHADER, VERTEX_ELEMENTS, SURFACE = 8 };
enum { CREATE = 1, BIND, VIEWPORT = 4, FRAMEBUFFER, VERTEX_BUFFERS, CLEAR, DRAW,
       CONSTANT_BUFFER = 12, BIND_SHADER = 31 };
#define CMD(op, obj, n) ((op) | ((obj) << 8) | ((n) << 16))
#define ONE 0x3f800000u
#define HALF 0x3f000000u

struct dma { void *phys, *mem; unsigned pages; };
static struct {
    unsigned width, height, resources;
    bool ctx, unusable;
    struct dma color, vertices;
    kg_draw draws[KG_MAX_DRAWS];
} frame;

static bool allocate(struct dma *buf, unsigned bytes) {
    unsigned pages = (bytes + PAGE_SIZE - 1) / PAGE_SIZE;
    void *phys = pmm_alloc_pages(pages);
    if (!phys) return false;
    *buf = (struct dma){phys, vmm_phys_to_virt(phys), pages};
    return true;
}
static void release(struct dma *buf) {
    for (unsigned i = 0; i < buf->pages; i++) pmm_free_page((uint8_t *)buf->phys + i * PAGE_SIZE);
    *buf = (struct dma){0};
}
static bool destroy_frame(void) {
    if (frame.ctx && !virgl_context(false)) goto failed;
    while (frame.resources)
        if (!virgl_release_resource(frame.resources--)) goto failed;
    /* A timed out queue could still have a DMA request in flight. */
    if (!virgl_available()) goto failed;
    release(&frame.color);
    release(&frame.vertices);
    frame.ctx = false;
    frame.width = frame.height = 0;
    return true;
failed:
    frame.unusable = true;
    return false;
}

/* Return the closest IEEE-754 representation of a nonnegative rational.
 * The kernel does not use or change task floating-point registers. */
static uint32_t ratio(unsigned n, unsigned d) {
    if (!n) return 0;
    uint64_t a = n, b = d;
    unsigned exponent = 127;
    while (a < b) { a <<= 1; exponent--; }
    while (a >= 2 * b) { b <<= 1; exponent++; }
    uint32_t sig = ((a << 23) + b / 2) / b;
    return ((exponent - 1) << 23) + sig;
}

static bool shader(unsigned handle, unsigned stage, const char *text, unsigned bytes) {
    uint32_t packet[256] = {0};
    unsigned words = (bytes + 3) / 4;
    if (words + 9 > sizeof(packet) / 4) return false;
    packet[0] = CMD(CREATE, SHADER, 5 + words);
    packet[1] = handle;
    packet[2] = stage;
    packet[3] = bytes;
    packet[4] = 128; /* TGSI parser token capacity */
    memcpy(packet + 6, text, bytes);
    packet[6 + words] = CMD(BIND_SHADER, 0, 2);
    packet[7 + words] = handle;
    packet[8 + words] = stage;
    return virgl_commands(packet, words + 9);
}
static bool pipeline(unsigned w, unsigned h) {
    static const char vert[] =
        "VERT\nDCL IN[0]\nDCL IN[1]\nDCL CONST[0]\nDCL OUT[0], POSITION\nDCL OUT[1], GENERIC[0]\n"
        "IMM[0] FLT32 {-1, -1, -1, 1}\n"
        "MAD OUT[0].xyz, IN[0], CONST[0], IMM[0]\nMOV OUT[0].w, IMM[0].wwww\n"
        "MOV OUT[1], IN[1]\nEND\n";
    static const char frag[] =
        "FRAG\nDCL IN[0], GENERIC[0], LINEAR\nDCL OUT[0], COLOR\nMOV OUT[0], IN[0]\nEND\n";
    static const char gradient[] =
        "FRAG\nDCL IN[0], GENERIC[0], LINEAR\nDCL IN[1], POSITION, LINEAR\n"
        "DCL CONST[0..1]\nDCL OUT[0], COLOR\nDCL TEMP[0..1]\n"
        "IMM[0] FLT32 {255, 0.00390625, 256, 0.00392156862745}\n"
        "FLR TEMP[0], IN[1]\nMUL TEMP[1], IN[0], IMM[0].xxxx\n"
        "ROUND TEMP[1], TEMP[1]\nMAD TEMP[1], CONST[0], TEMP[0].xxxx, TEMP[1]\n"
        "MAD TEMP[1], CONST[1], TEMP[0].yyyy, TEMP[1]\n"
        "MUL TEMP[1], TEMP[1], IMM[0].yyyy\nFRC TEMP[1], TEMP[1]\n"
        "MUL TEMP[1], TEMP[1], IMM[0].zzzz\nMUL OUT[0].xyz, TEMP[1], IMM[0].wwww\n"
        "MOV OUT[0].w, IN[0].wwww\nEND\n";
    uint32_t sx = ratio(w, 2), sy = ratio(h, 2);
    const uint32_t state[] = {
        CMD(CREATE, SURFACE, 5), COLOR_SURFACE, COLOR_RES, BGRA8, 0, 0,
        CMD(CREATE, SURFACE, 5), Z_SURFACE, Z_RES, Z16, 0, 0,
        CMD(FRAMEBUFFER, 0, 3), 1, Z_SURFACE, COLOR_SURFACE,
        CMD(CREATE, BLEND, 11), SOLID_BLEND, 0, 0, 15u << 27, 0, 0, 0, 0, 0, 0, 0,
        /* src alpha / one minus src alpha for points, while preserving dst alpha. */
        CMD(CREATE, BLEND, 11), POINT_BLEND, 0, 0, (15u << 27) | 1 | (3 << 4) | (19 << 9) |
                                                       (1 << 17) | (19 << 22), 0, 0, 0, 0, 0, 0, 0,
        CMD(CREATE, DSA, 5), NO_DEPTH, 0, 0, 0, 0,
        CMD(CREATE, DSA, 5), LESS_DEPTH, 7, 0, 0, 0, /* depth enable, write, LESS */
        CMD(CREATE, RASTER, 9), RASTER_OP, (1u << 29) | (1u << 30) | 2, ONE, 0, 0, ONE, 0, 0, 0,
        CMD(BIND, RASTER, 1), RASTER_OP,
        CMD(CREATE, VERTEX_ELEMENTS, 9), ELEMENTS, 0, 0, 0, RGB32F, 12, 0, 0, BGRA8,
        CMD(BIND, VERTEX_ELEMENTS, 1), ELEMENTS,
        CMD(VERTEX_BUFFERS, 0, 3), sizeof(kg_vertex), 0, VBO_RES,
        CMD(VIEWPORT, 0, 7), 0, sx, sy, HALF, sx, sy, HALF,
        CMD(CONSTANT_BUFFER, 0, 6), 0, 0, ratio(2, w), ratio(2, h), 0x40000000, ONE
    };
    return shader(VS, 0, vert, sizeof(vert)) && shader(GRADIENT_FS, 1, gradient, sizeof(gradient)) &&
           shader(FS, 1, frag, sizeof(frag)) &&
           virgl_commands(state, sizeof(state) / 4);
}
static bool prepare(unsigned w, unsigned h) {
    if (frame.unusable) return false;
    if (frame.width == w && frame.height == h) return true;
    if (!destroy_frame()) return false;
    unsigned pixels = w * h * 4, vb = KG_MAX_VERTICES * sizeof(kg_vertex);
    if (!allocate(&frame.color, pixels) || !allocate(&frame.vertices, vb)) goto failed;
    if (!(frame.ctx = virgl_context(true))) goto failed;
    if (!virgl_create_resource(COLOR_RES, 2, BGRA8, 2, w, h, (uintptr_t)frame.color.phys, pixels)) goto failed;
    frame.resources++;
    if (!virgl_create_resource(Z_RES, 2, Z16, 1, w, h, 0, 0)) goto failed;
    frame.resources++;
    if (!virgl_create_resource(VBO_RES, 0, R8, 16, vb, 1, (uintptr_t)frame.vertices.phys, vb)) goto failed;
    frame.resources++;
    if (!pipeline(w, h)) goto failed;
    frame.width = w;
    frame.height = h;
    return true;
failed:
    destroy_frame();
    return false;
}

static bool draw_frame(const kg_frame *f) {
    uint32_t stream[512] = {CMD(CLEAR, 0, 8), 5, /* depth and color0 */
        ratio((f->clear >> 16) & 255, 255), ratio((f->clear >> 8) & 255, 255),
        ratio(f->clear & 255, 255), ratio(f->clear >> 24, 255), 0, 0x3ff00000, 0};
    unsigned words = 9, first = 0;
    if (f->vertices && !virgl_transfer(VBO_RES, true, f->vertices * sizeof(kg_vertex), 1)) return false;
    for (unsigned i = 0; i < f->draws; i++) {
        kg_draw d = frame.draws[i];
        unsigned prim = d.mode == KG_POINTS ? 0 : d.mode == KG_LINES ? 1 : 4;
        if (d.mode == KG_GRADIENT) {
            const uint32_t steps[] = {CMD(CONSTANT_BUFFER, 0, 10), 1, 0,
                ratio((f->dx >> 16) & 255, 1), ratio((f->dx >> 8) & 255, 1), ratio(f->dx & 255, 1), 0,
                ratio((f->dy >> 16) & 255, 1), ratio((f->dy >> 8) & 255, 1), ratio(f->dy & 255, 1), 0};
            if (words + sizeof(steps) / 4 > sizeof(stream) / 4) {
                if (!virgl_commands(stream, words)) return false;
                words = 0;
            }
            memcpy(stream + words, steps, sizeof(steps));
            words += sizeof(steps) / 4;
        }
        const uint32_t draw[] = {
            CMD(BIND_SHADER, 0, 2), d.mode == KG_GRADIENT ? GRADIENT_FS : FS, 1,
            CMD(BIND, DSA, 1), d.mode == KG_DEPTH ? LESS_DEPTH : NO_DEPTH,
            CMD(BIND, BLEND, 1), d.mode == KG_POINTS ? POINT_BLEND : SOLID_BLEND,
            CMD(DRAW, 0, 12), first, d.count, prim, 0, 1, 0, 0, 0, 0, first, first + d.count - 1, 0
        };
        if (words + sizeof(draw) / 4 > sizeof(stream) / 4) {
            if (!virgl_commands(stream, words)) return false;
            words = 0;
        }
        memcpy(stream + words, draw, sizeof(draw));
        words += sizeof(draw) / 4;
        first += d.count;
    }
    return virgl_commands(stream, words) && virgl_transfer(COLOR_RES, false, f->width, f->height);
}

long virgl_frame_submit(const kg_request *r) {
    const kg_frame *f = &r->frame;
    if (!virgl_available() || frame.unusable) return -ENODEV;
    if (!f->width || !f->height || f->width > KG_WIDTH || f->height > KG_HEIGHT ||
        f->draws > KG_MAX_DRAWS || f->vertices > KG_MAX_VERTICES) return -EINVAL;
    if (copy_from_user(frame.draws, r->draws, f->draws * sizeof(kg_draw))) return -EFAULT;
    unsigned total = 0;
    for (unsigned i = 0; i < f->draws; i++) {
        kg_draw d = frame.draws[i];
        if (d.mode >= KG_PIPELINES || !d.count || d.count > f->vertices - total) return -EINVAL;
        unsigned arity = d.mode == KG_POINTS ? 1 : d.mode == KG_LINES ? 2 : 3;
        if (d.count % arity) return -EINVAL;
        total += d.count;
    }
    if (total != f->vertices) return -EINVAL;
    if (!prepare(f->width, f->height)) return -EOPNOTSUPP;
    if (copy_from_user(frame.vertices.mem, r->vertices, total * sizeof(kg_vertex))) return -EFAULT;
    return draw_frame(f) ? 0 : -EIO;
}

long virgl_frame_read(void *dst, size_t pitch) {
    size_t row = frame.width * sizeof(uint32_t);
    if (!frame.height || pitch < row || pitch > 65536 || pitch % 4) return -EINVAL;
    if (validate_user_write(dst, (frame.height - 1) * pitch + row)) return -EFAULT;
    for (unsigned y = 0; y < frame.height; y++) {
        void *out = (uint8_t *)dst + y * pitch;
        const void *in = (uint8_t *)frame.color.mem + y * row;
        size_t count = frame.width;
        __asm__ volatile ("cld; rep movsl" : "+D"(out), "+S"(in), "+c"(count) :: "memory");
    }
    return 0;
}

bool virgl_frame_selftest(void) {
    /* Precomputed IEEE-754 positions. The two samples also check row origin. */
    const uint32_t triangle[] = {0x41000000, 0x41000000, HALF, 0xff00ff00,
                                 0x42600000, 0x41000000, HALF, 0xff00ff00,
                                 0x41000000, 0x42600000, HALF, 0xff00ff00};
    kg_frame f = {.width = 64, .height = 64, .clear = 0xffff0000, .vertices = 3, .draws = 1};
    if (!prepare(f.width, f.height)) return false;
    frame.draws[0] = (kg_draw){KG_DEPTH, 3};
    memcpy(frame.vertices.mem, triangle, sizeof(triangle));
    bool ok = draw_frame(&f);
    const uint32_t *pixels = frame.color.mem;
    unsigned red = 0, green = 0;
    for (unsigned i = 0; i < 4096; i++) {
        red += pixels[i] == 0xffff0000;
        green += pixels[i] == 0xff00ff00;
    }
    ok = ok && green >= 1100 && green <= 1200 && green + red == 4096 &&
         pixels[16 * 64 + 16] == 0xff00ff00 && pixels[48 * 64 + 48] == 0xffff0000;
    klog(ok ? LOG_INFO : LOG_ERROR, "virtio-gpu: triangle readback red=%u green=%u total=4096 %s",
         red, green, ok ? "PASS" : "FAIL");
    /* Draw the same geometry farther away, then exercise the gradient shader
     * with channel wraparound at a known screen coordinate. */
    memcpy((uint8_t *)frame.vertices.mem + sizeof(triangle), triangle, sizeof(triangle));
    uint32_t *verts = frame.vertices.mem;
    for (unsigned i = 3; i < 6; i++) {
        verts[i * 4 + 2] = 0x3f400000; /* z = 0.75 */
        verts[i * 4 + 3] = 0xff0000ff;
    }
    f.vertices = frame.draws[0].count = 6;
    ok = ok && draw_frame(&f) && pixels[16 * 64 + 16] == 0xff00ff00;
    const uint32_t background[] = {0, 0, 0, 0xfffcfcfc, 0x43000000, 0, 0, 0xfffcfcfc,
                                   0, 0x43000000, 0, 0xfffcfcfc};
    memcpy(verts, background, sizeof(background));
    f.vertices = 3;
    f.dx = 0x010001;
    f.dy = 0x000101;
    frame.draws[0] = (kg_draw){KG_GRADIENT, 3};
    ok = ok && draw_frame(&f) && pixels[7 * 64 + 3] == 0xffff0306;
    klog(ok ? LOG_INFO : LOG_ERROR, "virtio-gpu: depth and gradient readback %s pixel=%x",
         ok ? "PASS" : "FAIL", pixels[7 * 64 + 3]);
    return destroy_frame() && ok;
}
