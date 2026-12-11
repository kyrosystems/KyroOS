#include "fb.h"
#include "ati2d.h"
#include "heap.h"
#include "kstring.h"

static fb_info_t current_fb;
static uint64_t mode_capacity;
uint64_t fb_mode_capacity(void) { return mode_capacity; }
static uint64_t graphics_owner = 0;

void fb_set_graphics_owner(uint64_t pid) { graphics_owner = pid; }
void fb_release_graphics_owner(uint64_t pid) {
  if (graphics_owner == pid) {
    graphics_owner = 0;
    fb_flush();
  }
}
static uint32_t *back_buffer = NULL;
static bool back_buffer_ready = false;

static uint32_t dirty_top = 0, dirty_bottom = 0; 
static bool     dirty_valid = false;
/* Pending solid background, followed by any dirty rows drawn over it. */
static bool clear_pending;
static uint32_t clear_color;

static inline void fb_mark_dirty(uint32_t y0, uint32_t y1) {
  if (!back_buffer_ready) return;
  if (y0 > y1) { uint32_t t = y0; y0 = y1; y1 = t; }
  if (y0 >= current_fb.height) return;
  if (y1 > current_fb.height) y1 = current_fb.height;
  if (!dirty_valid) {
    dirty_top = y0; dirty_bottom = y1; dirty_valid = true;
  } else {
    if (y0 < dirty_top) dirty_top = y0;
    if (y1 > dirty_bottom) dirty_bottom = y1;
  }
}

void fb_init(struct limine_framebuffer *fb) {
  current_fb.address = (uint64_t)fb->address;
  current_fb.width = fb->width;
  current_fb.height = fb->height;
  current_fb.pitch = fb->pitch;
  current_fb.bpp = fb->bpp;
  mode_capacity = fb->height * fb->pitch;
}

void fb_update_mode(uint32_t width, uint32_t height, uint32_t pitch) {
  current_fb.width = width; current_fb.height = height; current_fb.pitch = pitch;
  dirty_valid = false;
  fb_clear(0);
}

void fb_init_backbuffer() {
  uint64_t size = current_fb.height * current_fb.pitch;
  back_buffer = (uint32_t *)kmalloc(size);
  if (back_buffer) {
    memset(back_buffer, 0, size);
    back_buffer_ready = true;
  }
}

bool fb_is_backbuffer_initialized() { return back_buffer_ready; }

void fb_set_pixel(uint32_t x, uint32_t y, uint32_t color) {
  if (!back_buffer_ready || x >= current_fb.width || y >= current_fb.height) return;
  back_buffer[y * (current_fb.pitch / 4) + x] = color;
  if (!dirty_valid) { dirty_top = y; dirty_bottom = y + 1; dirty_valid = true; }
  else {
    if (y < dirty_top) dirty_top = y;
    if (y + 1 > dirty_bottom) dirty_bottom = y + 1;
  }
}

uint32_t fb_get_pixel(uint32_t x, uint32_t y) {
  if (!back_buffer_ready || x >= current_fb.width || y >= current_fb.height) return 0;
  return back_buffer[y * (current_fb.pitch / 4) + x];
}

void fb_clear(uint32_t color) {
  if (!back_buffer_ready) return;
  // Faster clear for 32bpp using memset if color is 0, else loop
  if (color == 0) {
      memset(back_buffer, 0, current_fb.height * current_fb.pitch);
  } else {
      for (uint32_t y = 0; y < current_fb.height; y++)
          for (uint32_t x = 0; x < current_fb.width; x++)
              back_buffer[y * (current_fb.pitch / 4) + x] = color;
  }
  if (ati2d_active() && !graphics_owner) {
      clear_pending = true;
      clear_color = color;
      dirty_valid = false;
  } else fb_mark_all_dirty();
}

void fb_draw_bitmap(int x, int y, const uint32_t *data, int w, int h) {
    for (int row = 0; row < h; row++) {
        for (int col = 0; col < w; col++) {
            uint32_t pixel = data[row * w + col];
            uint8_t a = (pixel >> 24) & 0xFF;
            if (a > 128)  
                fb_set_pixel(x + col, y + row, pixel & 0x00FFFFFF);
        }
    }
}

void fb_draw_rect(uint32_t x, uint32_t y, uint32_t w, uint32_t h, uint32_t color) {
  if (!back_buffer_ready || x >= current_fb.width || y >= current_fb.height) return;
  if (w > current_fb.width - x) w = current_fb.width - x;
  if (h > current_fb.height - y) h = current_fb.height - y;
  if (!w || !h) return;
  uint32_t stride = current_fb.pitch / 4;
  uint32_t *row = back_buffer + y * stride + x;
  for (uint32_t i = 0; i < h; i++, row += stride)
    for (uint32_t j = 0; j < w; j++) row[j] = color;

  /* A complete row erase after a hardware scroll can go straight to VRAM.
   * If there are earlier pending writes the normal flush preserves their order. */
  if (w == current_fb.width && !dirty_valid && !clear_pending && !graphics_owner &&
      ati2d_active() && ati2d_fill_rows(y, h, color)) return;
  fb_mark_dirty(y, y+h);
}

extern uint8_t font_bitmap[256][16];
#define FONT_WIDTH 8
#define FONT_HEIGHT 16

void fb_draw_char(char c, uint32_t x, uint32_t y, uint32_t fg, uint32_t bg) {
  if (!back_buffer_ready || x + FONT_WIDTH > current_fb.width || y + FONT_HEIGHT > current_fb.height) return;
  uint8_t *glyph = font_bitmap[(uint8_t)c];
  uint32_t pitch_px = current_fb.pitch / 4;
  for (int i = 0; i < FONT_HEIGHT; i++) {
    uint32_t *row = back_buffer + (y + i) * pitch_px + x;
    uint8_t bits = glyph[i];
    for (int j = 0; j < FONT_WIDTH; j++) {
      row[j] = (bits & (1 << (7 - j))) ? fg : bg;
    }
  }
  if (!dirty_valid) {
    dirty_top = y;
    dirty_bottom = y + FONT_HEIGHT;
    dirty_valid = true;
  } else {
    if (y < dirty_top) dirty_top = y;
    if (y + FONT_HEIGHT > dirty_bottom) dirty_bottom = y + FONT_HEIGHT;
  }
}

void fb_flush() {
  if (!back_buffer_ready || graphics_owner) return;
  clear_pending = false;
  memcpy((void *)current_fb.address, back_buffer, current_fb.height * current_fb.pitch);
  dirty_valid = false;
}

void fb_mark_all_dirty(void) {
  if (!back_buffer_ready) return;
  dirty_top = 0;
  dirty_bottom = current_fb.height;
  dirty_valid = true;
}

bool fb_flush_dirty(void) {
  if (!back_buffer_ready || graphics_owner) return false;
  bool filled = false;
  if (clear_pending) {
    clear_pending = false;
    filled = ati2d_clear(clear_color);
    if (!filled) fb_mark_all_dirty();
  }
  if (!dirty_valid) return filled;
  if (dirty_bottom <= dirty_top) { dirty_valid = false; return false; }
  uint64_t off_px  = (uint64_t)dirty_top * (current_fb.pitch / 4);
  uint64_t off_byt = (uint64_t)dirty_top * current_fb.pitch;
  uint64_t rows    = (uint64_t)(dirty_bottom - dirty_top);
  memcpy((uint8_t *)current_fb.address + off_byt,
         back_buffer + off_px, (size_t)(rows * current_fb.pitch));
  dirty_valid = false;
  return true;
}

void fb_copy_region(uint32_t src_y, uint32_t dst_y, uint32_t h) {
  if (!back_buffer_ready) return;
  uint32_t row_size = current_fb.pitch;
  if (!h || src_y == dst_y || src_y >= current_fb.height || dst_y >= current_fb.height ||
      h > current_fb.height-src_y || h > current_fb.height-dst_y) return;
  bool copied = false;
  if (ati2d_active() && !graphics_owner) {
    fb_flush_dirty();
    copied = ati2d_scroll(src_y, dst_y, h);
  }
  memmove(back_buffer + (dst_y * row_size / 4), back_buffer + (src_y * row_size / 4), (size_t)h * row_size);
  if (!copied) fb_mark_dirty(dst_y, dst_y+h);
}

const fb_info_t *fb_get_info() { return &current_fb; }
