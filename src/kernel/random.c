#include "random.h"
#include "kstring.h"
#include "log.h"
#include "errno.h"
#include "virtio_rng.h"

static int has_rdrand = -1;

static int rdrand_supported(void) {
    uint32_t eax = 1, ebx, ecx = 0, edx;
    __asm__ volatile("cpuid" : "+a"(eax), "=b"(ebx), "+c"(ecx), "=d"(edx));
    return (ecx & (1u << 30)) != 0;
}

void random_init(void) {
    has_rdrand = rdrand_supported();
    if (virtio_rng_init() == 0)
        klog(LOG_INFO, "RNG: VirtIO-RNG ready");
    else if (has_rdrand)
        klog(LOG_INFO, "RNG: RDRAND ready");
    else
        klog(LOG_ERROR, "RNG: no secure source, /dev/urandom reads fail");
}

static int rdrand_word(uint64_t *word) {
    for (unsigned attempt = 0; attempt < 16; attempt++) {
        unsigned char ok;
        uint64_t value;
        __asm__ volatile("rdrand %0" : "=r"(value), "=@ccc"(ok));
        if (ok) {
            *word = value;
            return 0;
        }
        __asm__ volatile("pause");
    }
    return -EIO;
}

uint64_t random_get_uint64(void) {
    uint64_t value = 0;
    if (rdrand_supported()) rdrand_word(&value);
    return value;
}

int random_get_bytes(void *buffer, size_t num_bytes) {
    if (!num_bytes) return 0;
    if (!buffer) return -EINVAL;
    if (has_rdrand < 0) random_init();
    if (virtio_rng_read(buffer, num_bytes) == 0) return 0;
    uint8_t *dst = buffer;
    size_t off = 0;
    while (off < num_bytes) {
        uint64_t word;
        if (!has_rdrand || rdrand_word(&word) < 0) {
            memset(buffer, 0, num_bytes);
            return -EIO;
        }
        size_t chunk = num_bytes - off;
        if (chunk > sizeof(word)) chunk = sizeof(word);
        memcpy(dst + off, &word, chunk);
        off += chunk;
    }
    return 0;
}
