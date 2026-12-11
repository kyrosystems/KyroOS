#ifndef KYRO_ATI2D_H
#define KYRO_ATI2D_H

#include <stdbool.h>
#include <stdint.h>

void ati2d_init(void);
bool ati2d_active(void);
bool ati2d_clear(uint32_t color);
bool ati2d_fill_rows(uint32_t y, uint32_t rows, uint32_t color);
bool ati2d_scroll(uint32_t src_y, uint32_t dst_y, uint32_t rows);

#endif
