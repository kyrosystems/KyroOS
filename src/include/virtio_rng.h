#ifndef KYRO_VIRTIO_RNG_H
#define KYRO_VIRTIO_RNG_H
#include <stddef.h>

int virtio_rng_init(void);
int virtio_rng_read(void *dst, size_t bytes);
#endif
