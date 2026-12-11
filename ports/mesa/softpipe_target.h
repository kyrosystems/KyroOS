#ifndef KYRO_SOFTPIPE_TARGET_H
#define KYRO_SOFTPIPE_TARGET_H
#include <stdint.h>
int sp_target_init(unsigned width, unsigned height);
void sp_target_viewport(int x, int y, int width, int height);
void sp_target_clear(unsigned mask, uint32_t color, uint32_t depth);
void sp_target_readback(uint32_t *buffer, unsigned pitch);
void sp_target_destroy(void);
#endif
