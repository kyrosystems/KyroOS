#ifndef KYRO_TTY_IO_H
#define KYRO_TTY_IO_H
#include <stdint.h>

#define TIOCGPGRP 0x540f
#define TIOCSPGRP 0x5410
#define TIOCGWINSZ 0x5413
struct winsize {
    uint16_t ws_row, ws_col, ws_xpixel, ws_ypixel;
};

#endif
