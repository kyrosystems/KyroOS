#ifndef RANDOM_H
#define RANDOM_H

#include <stddef.h>
#include <stdint.h>

void random_init(void);

// Return 0 only for a complete read. No timer or deterministic fallback.
int random_get_bytes(void *buffer, size_t num_bytes);

// For panic-screen decoration only. Never waits for a virtual device.
uint64_t random_get_uint64(void);

#endif
