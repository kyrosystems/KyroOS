#ifndef KYRO_VIRTIO_GPU_H
#define KYRO_VIRTIO_GPU_H
#include "pci.h"
#include <stdbool.h>
#include "kyro_gpu.h"
void virtio_gpu_init(pci_device_t *dev);
bool virgl_available(void);
bool virgl_context(bool create);
bool virgl_create_resource(unsigned id, unsigned target, unsigned format, unsigned bind,
                           unsigned width, unsigned height, uint64_t phys, unsigned size);
bool virgl_release_resource(unsigned id);
bool virgl_transfer(unsigned id, bool upload, unsigned width, unsigned height);
bool virgl_commands(const uint32_t *words, unsigned count);
bool virgl_frame_selftest(void);
long virgl_frame_submit(const kg_request *r);
long virgl_frame_read(void *dst, size_t pitch);
#endif
