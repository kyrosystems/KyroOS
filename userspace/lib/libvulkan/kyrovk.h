#ifndef KYROVK_H
#define KYROVK_H
#include <vulkan/vulkan.h>
#include <stdbool.h>

#include <kyro_gpu.h>

const kg_info *kyrovk_gpu(void);
unsigned kyrovk_completed(void);
bool kyrovk_begin(uint32_t color);
bool kyrovk_depth(uint32_t *depth, uint32_t clear);
void kyrovk_cpu(void);
bool kyrovk_line(int x, int y, int x1, int y1, uint32_t color);
void kyrovk_gradient(uint32_t color, uint32_t dx, uint32_t dy);
bool kyrovk_point(unsigned x, unsigned y, uint32_t color);
bool kyrovk_rect(int x, int y, int right, int bottom, uint32_t color);
bool kyrovk_enqueue(const VkVertex3D *a, const VkVertex3D *b, const VkVertex3D *c,
                    uint32_t *depth, bool normalized);
void kyrovk_finish(uint32_t *buffer);
int gfx_platform_present(void);
void kyrovk_present(void);
void kyrovk_triangle(const VkVertex3D *a, const VkVertex3D *b, const VkVertex3D *c,
                     uint32_t *depth, bool normalized);

static inline void kyrovk_fill(uint32_t *dst, size_t count, uint32_t pixel) {
    typedef uint32_t block __attribute__((vector_size(16),aligned(1),may_alias));
    block value = {pixel,pixel,pixel,pixel};
    while (count >= 16) {
        block *p = (block *)dst;
        p[0] = p[1] = p[2] = p[3] = value;
        dst += 16;
        count -= 16;
    }
    while (count--) *dst++ = pixel;
}
#endif
