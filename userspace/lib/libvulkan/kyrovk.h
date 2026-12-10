#ifndef KYROVK_H
#define KYROVK_H
#include <vulkan/vulkan.h>
#include <stdbool.h>

// Private bridge between native surfaces, GL and the software Vulkan queue.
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
