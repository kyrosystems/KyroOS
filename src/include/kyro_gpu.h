#ifndef KYRO_GPU_H
#define KYRO_GPU_H
#include <stdint.h>

/* Fixed-size little-endian wire format. No guest pointers or shader code. */
/* Vulkan physical device types occupy 0..4. Virgl identifies a separate GL transport. */
#define KG_DEVICE_VIRGL 0x10000u
#define KG_MAGIC 0x3147564bu
#define KG_BAR_SIZE (64u << 20)
#define KG_MAX_VERTICES 131072u
#define KG_MAX_DRAWS 4096u
#define KG_WIDTH 3840u
#define KG_HEIGHT 2160u
enum { KG_IDLE, KG_PENDING, KG_DONE, KG_ERROR };
enum { KG_DEPTH, KG_FLAT, KG_POINTS, KG_LINES, KG_GRADIENT, KG_PIPELINES };
typedef struct { float x, y, z; uint32_t color; } kg_vertex;
typedef struct { uint32_t mode, count; } kg_draw;
typedef struct { uint32_t width, height, clear, vertices, draws, dx, dy; } kg_frame;
typedef struct { uint32_t type, vendor, device; char name[128]; } kg_info;
typedef struct {
    uint32_t magic, state;
    kg_info info;
    kg_frame frame;
    kg_draw draws[KG_MAX_DRAWS];
    kg_vertex vertices[KG_MAX_VERTICES];
    uint32_t pixels[KG_WIDTH * KG_HEIGHT];
} kg_bar;
_Static_assert(sizeof(kg_bar) <= KG_BAR_SIZE, "GPU BAR overflow");
_Static_assert(sizeof(kg_vertex) == 16, "vertex ABI");

/* Local syscall arguments, never visible to the host. */
typedef struct {
    kg_frame frame;
    const kg_draw *draws;
    const kg_vertex *vertices;
} kg_request;
#endif
